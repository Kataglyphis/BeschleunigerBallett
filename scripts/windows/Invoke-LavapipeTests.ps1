#requires -Version 7.0
<#
.SYNOPSIS
  Runs commitTestSuite tests on Mesa's lavapipe, one process per test, on a Windows host without a GPU driver.
.DESCRIPTION
  Provisions a pinned, SHA256-checked lavapipe and Khronos loader for the host's arch, registers the ICD, and runs every
  test -Filter selects from -RepoRoot, one process each and -Jobs at a time as ctest runs them on Linux; $aloneTests
  run by themselves. A test's output is printed whole once it ends, not while it runs. Prints one
  `TESTS: passed=<n> failed=<n> skipped=<n>` line; a failure, a skip or no pass at all exits 1. With the validation layer
  -StageTests puts in vulkan-layers\ beside the suite (x64), the Release suite validates, sync included, and a test that
  logs a VUID or SYNC-HAZARD fails. The Windows x64 lane's host step and the arm64 lane's GPU job call it (docs/source/ci.md,
  docs/source/gpu-golden-testing.md).
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)][string]$Suite,
  [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path,
  # The GUI input sweep is excluded for time, as on Linux.
  [string]$Filter = 'GoldenRender.*:Integration.*:-GoldenRender.GuiInputSweepNeverCrashesOrLosesTheDevice',
  [string]$ToolDir = (Join-Path ($env:RUNNER_TEMP ?? [IO.Path]::GetTempPath()) 'lavapipe'),
  # Which of -Parts equal shares to run, so several jobs can split the suite.
  [int]$Part = 1,
  [ValidateRange(1, 64)][int]$Parts = 1,
  # Twice ctest's limit on Linux: the longest path-traced golden took 734 s on all four threads, and a pair halves them.
  [int]$TimeoutSeconds = 3000,
  [ValidateRange(1, 8)][int]$Jobs = 2
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
# Exit codes are read below; a failing test must be counted, not thrown.
$PSNativeCommandUseErrorActionPreference = $false

# The pins, the downloads and the ICD registration have one owner: the hub's host provisioner.
$installer = Join-Path $RepoRoot 'third_party\ANTfrastructure\windows\scripts\host\Install-LavapipeHost.ps1'
if (-not (Test-Path -LiteralPath $installer)) { throw "Required script not found: $installer (run: git submodule update --init --recursive third_party/ANTfrastructure)" }
$tools = & $installer -ToolDir $ToolDir
$suitePath = (Resolve-Path -LiteralPath $Suite).Path

# They raise a window or grab the cursor, and the desktop has one of each; the Pester suite holds the list to the sources.
$aloneTests = @(
  'Integration.AWindowOpenedOverTheEditorLeavesTheDriversPointerAlone'
  'Integration.TheCameraTabSavesShowsFliesThroughAndRemovesViews'
  'Integration.TheLooksPressOverTheSceneLeavesTheFocusedPanel'
)

function Get-TestName([string[]]$Listing) {
  # --gtest_list_tests prints "Suite." then indented names; DISABLED_ tests are listed but never run.
  $suiteName = ''
  foreach ($line in $Listing) {
    $text = ($line -replace '#.*$', '').TrimEnd()
    if ($text -match '^(\S+)\.$') { $suiteName = $Matches[1]; continue }
    if ($text -match '^\s+(\S+)$' -and $suiteName -and -not $Matches[1].StartsWith('DISABLED_')) { "$suiteName.$($Matches[1])" }
  }
}

function Select-TestPart([string[]]$Tests, [int]$Part, [int]$Parts) {
  # Every n-th test: the slow ones stand side by side in the listing.
  if ($Part -lt 1 -or $Part -gt $Parts) { throw "-Part $Part is not one of $Parts" }
  for ($index = $Part - 1; $index -lt $Tests.Count; $index += $Parts) { $Tests[$index] }
}

function Restore-EnvironmentVariable([string]$Name, [AllowNull()][string]$Value) {
  # A variable the run found unset is removed, not left empty: .NET keeps an empty one on some platforms.
  if ([string]::IsNullOrEmpty($Value)) { Remove-Item -LiteralPath "Env:$Name" -ErrorAction SilentlyContinue }
  else { Set-Item -LiteralPath "Env:$Name" -Value $Value }
}

function Get-TestOutcome([string]$Json, [int]$ExitCode, [bool]$TimedOut = $false) {
  # Keep the process verdict and JSON evidence separate so a crash cannot look like a pixel assertion.
  $jsonPresent = Test-Path -LiteralPath $Json
  $status = 'failed'
  $reason = ''
  if ($TimedOut) { $reason = 'process timed out' }
  elseif ($ExitCode -ne 0) { $reason = "process exited $ExitCode" }
  elseif (-not $jsonPresent) { $reason = 'gtest JSON is missing' }
  else {
    try {
      $case = (Get-Content -LiteralPath $Json -Raw | ConvertFrom-Json -ErrorAction Stop).testsuites[0].testsuite[0]
      if ($null -eq $case) { $reason = 'gtest JSON has no test result' }
      elseif ($case.PSObject.Properties['failures'] -and $case.failures -and @($case.failures).Count -gt 0) { $reason = 'gtest assertion failed' }
      elseif ($case.result -eq 'SKIPPED') { $status = 'skipped'; $reason = 'gtest skipped the case' }
      else { $status = 'passed' }
    } catch {
      $reason = "gtest JSON could not be read: $($_.Exception.Message)"
    }
  }
  return [pscustomobject]@{ Status = $status; Reason = $reason; JsonPresent = $jsonPresent }
}

function Wait-TestProcess([Diagnostics.Process]$Process, [string]$Test, [int]$TimeoutSeconds) {
  $timedOut = -not $Process.WaitForExit($TimeoutSeconds * 1000)
  if ($timedOut) {
    try { $Process.Kill($true) } catch [InvalidOperationException] { Write-Host "$Test exited while the timeout kill was sent" }
    if (-not $Process.WaitForExit(10000)) { throw "$Test did not exit within 10 seconds after the timeout kill" }
  } else {
    $Process.WaitForExit()
  }
  return $timedOut
}

function Write-TestResult {
  param(
    [string]$Test, [pscustomobject]$Verdict, [string[]]$Output, [int]$ExitCode,
    [string]$Json, [string]$Stdout, [string]$Stderr, [Diagnostics.Stopwatch]$Clock,
    [hashtable]$Counts, [System.Collections.Generic.List[string]]$NotPassed
  )
  # A validation error fails an otherwise passed case without losing its raw process evidence.
  $findings = @($Output | Where-Object { $_ -match 'VUID-|SYNC-HAZARD' })
  if ($findings.Count -gt 0 -and $Verdict.Status -eq 'passed') {
    Write-Host "::error::$Test logged $($findings.Count) validation message(s), first: $($findings[0])"
    $Verdict.Status = 'failed'
    $Verdict.Reason = 'validation message in process output'
  }
  $outcome = $Verdict.Status
  $Counts[$outcome]++
  Write-Host "=== $Test $outcome ($([int]$Clock.Elapsed.TotalSeconds) s)"
  if ($outcome -ne 'passed') {
    $jsonState = if ($Verdict.JsonPresent) { 'present' } else { 'missing' }
    Write-Host "::error::$Test ${outcome}: $($Verdict.Reason); exit code=$ExitCode; JSON=$jsonState; stdout=$Stdout; stderr=$Stderr; json=$Json"
    $NotPassed.Add("$Test $outcome ($($Verdict.Reason), exit $ExitCode, JSON $jsonState)")
  }
}

function Split-TestList([string[]]$Tests, [string[]]$Alone) {
  return [pscustomobject]@{ Alone = @($Tests | Where-Object { $_ -in $Alone }); Shared = @($Tests | Where-Object { $_ -notin $Alone }) }
}

function Open-TestRun([string]$Suite, [string]$Test, [string]$Results) {
  $json = Join-Path $Results (($Test -replace '[\\/:*?<>|]', '_') + '.json')
  $stdout = [IO.Path]::ChangeExtension($json, '.out.txt')
  $stderr = [IO.Path]::ChangeExtension($json, '.err.txt')
  $clock = [Diagnostics.Stopwatch]::StartNew()
  $process = Start-Process -FilePath $Suite -ArgumentList @("--gtest_filter=$Test", "--gtest_output=json:`"$json`"") `
    -NoNewWindow -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
  # Read once now: without it ExitCode stays empty for a process started this way.
  $null = $process.Handle
  return [pscustomobject]@{ Test = $Test; Process = $process; Clock = $clock; Json = $json; Stdout = $stdout; Stderr = $stderr }
}

function Close-TestRun {
  param([pscustomobject]$Run, [int]$TimeoutSeconds, [hashtable]$Counts, [System.Collections.Generic.List[string]]$NotPassed)
  $left = [Math]::Max(0, $TimeoutSeconds - [int][Math]::Floor($Run.Clock.Elapsed.TotalSeconds))
  $timedOut = Wait-TestProcess -Process $Run.Process -Test $Run.Test -TimeoutSeconds $left
  $verdict = Get-TestOutcome -Json $Run.Json -ExitCode $Run.Process.ExitCode -TimedOut:$timedOut
  $output = @(foreach ($log in $Run.Stdout, $Run.Stderr) { if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log } })
  # The header comes with the output, so two tests that ran together stay two blocks of the log.
  Write-Host "=== $($Run.Test)"
  $output | Write-Host
  # Most tests ignore validation messages, so the captured output is where a VUID or a sync hazard surfaces.
  Write-TestResult -Test $Run.Test -Verdict $verdict -Output $output -ExitCode $Run.Process.ExitCode `
    -Json $Run.Json -Stdout $Run.Stdout -Stderr $Run.Stderr -Clock $Run.Clock -Counts $Counts -NotPassed $NotPassed
}

function Invoke-TestGroup {
  param(
    [string]$Suite, [AllowEmptyCollection()][string[]]$Tests, [string]$Results, [int]$Jobs, [int]$TimeoutSeconds,
    [hashtable]$Counts, [System.Collections.Generic.List[string]]$NotPassed
  )
  $waiting = [System.Collections.Generic.Queue[string]]::new([string[]]@($Tests))
  $running = [System.Collections.Generic.List[pscustomobject]]::new()
  $priorThreads = $env:LP_NUM_THREADS
  # Every lavapipe takes a thread a core by default, so tests that run together share the cores out.
  if ($Jobs -gt 1) { $env:LP_NUM_THREADS = [string][Math]::Max(1, [Math]::Floor([Environment]::ProcessorCount / $Jobs)) }
  try {
    while ($waiting.Count -gt 0 -or $running.Count -gt 0) {
      while ($waiting.Count -gt 0 -and $running.Count -lt $Jobs) {
        $running.Add((Open-TestRun -Suite $Suite -Test $waiting.Dequeue() -Results $Results))
      }
      $done = @($running | Where-Object { $_.Process.HasExited -or $_.Clock.Elapsed.TotalSeconds -ge $TimeoutSeconds })
      foreach ($run in $done) {
        Close-TestRun -Run $run -TimeoutSeconds $TimeoutSeconds -Counts $Counts -NotPassed $NotPassed
        $null = $running.Remove($run)
      }
      if ($done.Count -eq 0) { Start-Sleep -Milliseconds 100 }
    }
  } finally {
    # Only an error leaves a test running here; it must not outlive the script.
    foreach ($run in $running) { if (-not $run.Process.HasExited) { $run.Process.Kill($true) } }
    Restore-EnvironmentVariable -Name 'LP_NUM_THREADS' -Value $priorThreads
  }
}

# Beside the suite, so it wins over any vulkan-1.dll the image put in System32.
Copy-Item -LiteralPath (Join-Path $tools.LoaderDir 'vulkan-1.dll') -Destination (Split-Path $suitePath) -Force

# Windows clamps a new window to the desktop, and the goldens frame a 1200x768 view; a hosted runner's desktop is 1024x768.
Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
public static class KataglyphisDesktop {
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
  struct DevMode {
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
    public short SpecVersion, DriverVersion, Size, DriverExtra;
    public int Fields, PositionX, PositionY, Orientation, FixedOutput;
    public short Color, Duplex, YResolution, TTOption, Collate;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string FormName;
    public short LogPixels;
    public int BitsPerPel, PelsWidth, PelsHeight, DisplayFlags, DisplayFrequency, IcmMethod, IcmIntent, MediaType, DitherType, Reserved1, Reserved2, PanningWidth, PanningHeight;
  }
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettings(string device, int mode, ref DevMode devMode);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettings(ref DevMode devMode, int flags);
  [DllImport("user32.dll")] static extern int GetSystemMetrics(int index);
  [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
  static KataglyphisDesktop() { SetProcessDPIAware(); }
  public static string Current() { return GetSystemMetrics(0) + "x" + GetSystemMetrics(1); }
  public static bool Fits(int width, int height) { return GetSystemMetrics(0) >= width && GetSystemMetrics(1) >= height; }
  public static int Resize(int width, int height) {
    var mode = new DevMode();
    mode.Size = (short)Marshal.SizeOf(typeof(DevMode));
    if (!EnumDisplaySettings(null, -1, ref mode)) { return -100; }
    mode.PelsWidth = width;
    mode.PelsHeight = height;
    mode.Fields = 0x80000 | 0x100000;
    return ChangeDisplaySettings(ref mode, 0);
  }
}
'@
Write-Host "desktop: $([KataglyphisDesktop]::Current())"
# Only on a CI runner: on a workstation this would change the owner's display mode.
foreach ($size in @(1920, 1080), @(1600, 900), @(1280, 1024)) {
  if ($env:GITHUB_ACTIONS -ne 'true' -or [KataglyphisDesktop]::Fits(1280, 900)) { break }
  Write-Host "ChangeDisplaySettings $($size -join 'x'): $([KataglyphisDesktop]::Resize($size[0], $size[1])) -> $([KataglyphisDesktop]::Current())"
}
if (-not [KataglyphisDesktop]::Fits(1280, 900)) { Write-Warning "the desktop stays $([KataglyphisDesktop]::Current()); windows will be clamped and framing-sensitive goldens may fail" }

$summary = @(& (Join-Path $tools.LoaderDir 'vulkaninfo.exe') --summary 2>&1 | ForEach-Object { "$_" })
$summary | Write-Host
if (-not ($summary -match 'llvmpipe')) { throw 'vulkaninfo lists no llvmpipe device; the ICD registration did not take' }

# The Release suite validates only with the layer Build-Windows.ps1 -StageTests puts beside it, sync validation included.
$layerDir = Join-Path (Split-Path $suitePath) 'vulkan-layers'
$layerJson = Join-Path $layerDir 'VkLayer_khronos_validation.json'
$validating = Test-Path -LiteralPath $layerJson
$layerKey = $null
if ($validating) {
  # An elevated loader ignores VK_ADD_LAYER_PATH, so the run registers the layer (docs/source/gpu-golden-testing.md).
  $identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
  $elevated = $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
  $layerKey = if ($elevated) { 'HKLM:\SOFTWARE\Khronos\Vulkan\ExplicitLayers' } else { 'HKCU:\SOFTWARE\Khronos\Vulkan\ExplicitLayers' }
  $env:KATAGLYPHIS_VULKAN_VALIDATION = '1'
  $env:VK_KHRONOS_VALIDATION_VALIDATE_SYNC = '1'
  # Both default off and hide a class each: a load op after another pass's store, a shader's descriptor accesses.
  $env:VK_KHRONOS_VALIDATION_SYNCVAL_LOAD_OP_AFTER_STORE_OP_VALIDATION = '1'
  $env:VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC = '1'
}
Write-Host "validation layer: $(if ($validating) { "$layerJson (registered under $layerKey), sync validation on" } else { 'none staged; the suites run unvalidated' })"

$listing = @(& $suitePath --gtest_list_tests "--gtest_filter=$Filter" 2>&1 | ForEach-Object { "$_" })
if ($LASTEXITCODE -ne 0) { $listing | Write-Host; throw "listing the tests exited $LASTEXITCODE" }
$tests = @(Get-TestName -Listing $listing)
if ($tests.Count -eq 0) { throw "-Filter $Filter selects no test" }
$listed = $tests.Count
$tests = @(Select-TestPart -Tests $tests -Part $Part -Parts $Parts)
Write-Host "part $Part of ${Parts}: $($tests.Count) of $listed tests"
if ($tests.Count -eq 0) { throw "part $Part of $Parts holds no test" }

# A fresh ignored run directory prevents stale JSON from making a later invocation look green.
$runName = '{0}-{1}-{2}' -f (Get-Date -AsUTC -Format 'yyyyMMddTHHmmssZ'), $PID, [guid]::NewGuid().ToString('N')
$results = Join-Path $RepoRoot "logs\lavapipe\$runName"
New-Item -ItemType Directory -Force -Path $results | Out-Null
Write-Host "lavapipe results: $results"
# Each test process bakes the same sky; this run's folder shares one IBL bake, and finally gives the shell its old value.
$priorIblCache = $env:KATAGLYPHIS_IBL_CACHE_DIR
if (-not $priorIblCache) { $env:KATAGLYPHIS_IBL_CACHE_DIR = Join-Path $results 'ibl-cache' }
Write-Host "IBL bake cache: $env:KATAGLYPHIS_IBL_CACHE_DIR"
Write-Host "$($tests.Count) tests, $Jobs at a time on $([Environment]::ProcessorCount) cores"
$counts = @{ passed = 0; failed = 0; skipped = 0 }
$notPassed = [System.Collections.Generic.List[string]]::new()
Push-Location -LiteralPath $RepoRoot
try {
  if ($layerKey) {
    New-Item -Path $layerKey -Force | Out-Null
    New-ItemProperty -Path $layerKey -Name $layerJson -PropertyType DWord -Value 0 -Force | Out-Null
  }
  $plan = Split-TestList -Tests $tests -Alone $aloneTests
  $common = @{ Suite = $suitePath; Results = $results; TimeoutSeconds = $TimeoutSeconds; Counts = $counts; NotPassed = $notPassed }
  # Alone first: the first of them also fills the IBL cache, so no pair bakes the same sky twice.
  Invoke-TestGroup @common -Tests $plan.Alone -Jobs 1
  Invoke-TestGroup @common -Tests $plan.Shared -Jobs $Jobs
} finally {
  if ($layerKey) { Remove-ItemProperty -Path $layerKey -Name $layerJson -ErrorAction SilentlyContinue }
  Restore-EnvironmentVariable -Name 'KATAGLYPHIS_IBL_CACHE_DIR' -Value $priorIblCache
  Pop-Location
}

$line = "TESTS: passed=$($counts.passed) failed=$($counts.failed) skipped=$($counts.skipped)"
Write-Output $line
if ($env:GITHUB_STEP_SUMMARY) {
  "### $(Split-Path $suitePath -Leaf) on lavapipe ($env:PROCESSOR_ARCHITECTURE)`n`n$line`n`n$(@($notPassed | ForEach-Object { "- $_" }) -join "`n")" |
    Out-File -Append -Encoding utf8 -FilePath $env:GITHUB_STEP_SUMMARY
}
foreach ($entry in $notPassed) { Write-Host "::error::$entry" }
# A skip is a test that did not run, which is what this job exists to prevent.
if ($counts.failed -gt 0 -or $counts.skipped -gt 0 -or $counts.passed -eq 0) { exit 1 }
exit 0
