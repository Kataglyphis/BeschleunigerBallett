#requires -Version 7.0

# A stand-in suite of real processes: what runs together, what the log shows and what a timeout ends. No GPU, no window.
BeforeAll {
  Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\tests\TestHarness.psm1') -Function Get-ScriptFunctionDefinition -ErrorAction Stop
  $script:scriptPath = Join-Path $PSScriptRoot '..\Invoke-LavapipeTests.ps1'
  . (Get-ScriptFunctionDefinition -ScriptPath $script:scriptPath -FunctionName Get-TestOutcome, Wait-TestProcess, Write-TestResult, Restore-EnvironmentVariable, Split-TestList, Open-TestRun, Close-TestRun, Invoke-TestGroup)

  $script:repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
  $script:fixtureDir = Join-Path $script:repoRoot ('logs\tests\lavapipe-pairs-' + [guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory -Force -Path $script:fixtureDir | Out-Null

  # Each case leaves a file while it runs, so the others can tell who runs beside them.
  Set-Content -LiteralPath (Join-Path $script:fixtureDir 'suite.ps1') -Encoding utf8 -Value @'
$null = $env:FIXTURE_ARGUMENTS -match '^--gtest_filter=(\S+) --gtest_output=json:"?([^"]+)'
$name, $json = $Matches[1], $Matches[2]
$mark = Join-Path (Split-Path $json) "$name.running"
Set-Content -LiteralPath $mark -Value $PID
$beside = 0
"$name begins with threads '$env:LP_NUM_THREADS'"
$until = [DateTime]::UtcNow.AddSeconds($(if ($name -like 'Meet.*') { 20 } elseif ($name -eq 'Hang.Forever') { 120 } else { 0.5 }))
do {
  $beside = [Math]::Max($beside, @(Get-ChildItem -LiteralPath (Split-Path $json) -Filter '*.running').Count)
  Start-Sleep -Milliseconds 50
} while ([DateTime]::UtcNow -lt $until -and -not ($name -like 'Meet.*' -and $beside -ge 2))
# A Meet waits a moment longer, so its partner sees it too.
if ($name -like 'Meet.*') { Start-Sleep -Seconds 1 }
if ($name -like 'Log.Vuid*') { [Console]::Error.WriteLine('VUID-from-the-fixture') }
"$name ends beside $beside"
Remove-Item -LiteralPath $mark
Set-Content -LiteralPath $json -Value '{"testsuites":[{"testsuite":[{"result":"COMPLETED"}]}]}'
exit $(if ($name -like '*.Fails') { 1 } else { 0 })
'@
  $pwsh = (Get-Process -Id $PID).Path
  # The arguments travel in a variable: pwsh -File cuts one in two behind its colon.
  if ($IsWindows) {
    $script:suite = Join-Path $script:fixtureDir 'suite.cmd'
    Set-Content -LiteralPath $script:suite -Encoding ascii -Value "@set FIXTURE_ARGUMENTS=%*`r`n@`"$pwsh`" -NoProfile -File `"%~dp0suite.ps1`""
  } else {
    $script:suite = Join-Path $script:fixtureDir 'suite.sh'
    Set-Content -LiteralPath $script:suite -Value "#!/bin/sh`nFIXTURE_ARGUMENTS=`"`$*`" exec '$pwsh' -NoProfile -File `"`$(dirname `"`$0`")/suite.ps1`""
    chmod +x $script:suite
  }

  function Invoke-Fixture([string[]]$Tests, [int]$Jobs, [int]$TimeoutSeconds = 60) {
    $results = Join-Path $script:fixtureDir ([guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $results | Out-Null
    $counts = @{ passed = 0; failed = 0; skipped = 0 }
    $notPassed = [System.Collections.Generic.List[string]]::new()
    $log = @(Invoke-TestGroup -Suite $script:suite -Tests $Tests -Results $results -Jobs $Jobs -TimeoutSeconds $TimeoutSeconds `
        -Counts $counts -NotPassed $notPassed 6>&1 | ForEach-Object { "$_" })
    return [pscustomobject]@{ Counts = $counts; NotPassed = $notPassed; Log = $log; Results = $results }
  }
}

AfterAll { Remove-Item -LiteralPath $script:fixtureDir -Recurse -Force }

Describe 'Lavapipe tests in pairs' {
  It 'runs two at a time and never a third' {
    $run = Invoke-Fixture -Tests 'Meet.A', 'Meet.B', 'Meet.C', 'Meet.D' -Jobs 2
    $run.Counts.passed | Should -Be 4
    @($run.Log -match 'ends beside 2$').Count | Should -Be 4
  }

  It 'keeps the output of each test in one piece, under its own header' {
    $run = Invoke-Fixture -Tests 'Meet.A', 'Meet.B' -Jobs 2
    foreach ($name in 'Meet.A', 'Meet.B') {
      $at = $run.Log.IndexOf("=== $name")
      $at | Should -BeGreaterOrEqual 0
      $run.Log[$at + 1] | Should -Match "^$name begins"
      $run.Log[$at + 2] | Should -Match "^$name ends"
      $run.Log[$at + 3] | Should -Match "^=== $name passed \(\d+ s\)$"
    }
  }

  It 'shares the cores out between a pair and gives the variable back' {
    $prior = $env:LP_NUM_THREADS
    try {
      $env:LP_NUM_THREADS = '7'
      $run = Invoke-Fixture -Tests 'Any.A', 'Any.B' -Jobs 2
      $share = [Math]::Max(1, [Math]::Floor([Environment]::ProcessorCount / 2))
      @($run.Log -match "begins with threads '$share'").Count | Should -Be 2
      $env:LP_NUM_THREADS | Should -Be '7'
    } finally { Restore-EnvironmentVariable -Name 'LP_NUM_THREADS' -Value $prior }
  }

  It 'runs a group of one by itself, on every core' {
    $prior = $env:LP_NUM_THREADS
    try {
      Restore-EnvironmentVariable -Name 'LP_NUM_THREADS' -Value $null
      $run = Invoke-Fixture -Tests 'Any.A', 'Any.B' -Jobs 1
      @($run.Log -match 'ends beside 1$').Count | Should -Be 2
      @($run.Log -match "begins with threads ''").Count | Should -Be 2
    } finally { Restore-EnvironmentVariable -Name 'LP_NUM_THREADS' -Value $prior }
  }

  It 'counts each verdict on its own test' {
    $run = Invoke-Fixture -Tests 'Any.Passes', 'Any.Fails', 'Log.Vuid', 'Any.PassesToo' -Jobs 2
    $run.Counts.passed | Should -Be 2
    $run.Counts.failed | Should -Be 2
    @($run.NotPassed -match '^Any\.Fails failed \(process exited 1').Count | Should -Be 1
    @($run.NotPassed -match '^Log\.Vuid failed \(validation message').Count | Should -Be 1
  }

  It 'ends a hung test at its own limit and lets the others run' {
    $run = Invoke-Fixture -Tests 'Hang.Forever', 'Any.A', 'Any.B' -Jobs 2 -TimeoutSeconds 12
    $run.Counts.passed | Should -Be 2
    $run.Counts.failed | Should -Be 1
    $run.NotPassed[0] | Should -Match '^Hang\.Forever failed \(process timed out'
    $hung = [int](Get-Content -LiteralPath (Join-Path $run.Results 'Hang.Forever.running'))
    Get-Process -Id $hung -ErrorAction SilentlyContinue | Should -BeNullOrEmpty
  }

  It 'does nothing for an empty group' {
    $run = Invoke-Fixture -Tests @() -Jobs 1
    $run.Log.Count | Should -Be 0
  }
}

Describe 'Lavapipe tests that run alone' {
  BeforeAll {
    $ast = [Management.Automation.Language.Parser]::ParseFile($script:scriptPath, [ref]$null, [ref]$null)
    $list = $ast.Find({ param($node) $node -is [Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -eq '$aloneTests' }, $true)
    $script:alone = @($list.Right.FindAll({ param($node) $node -is [Management.Automation.Language.StringConstantExpressionAst] }, $true).Value)
    # Each GPU test's name and body, up to the next test.
    $script:bodies = @{}
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $script:repoRoot 'Test\commit\VulkanEngine') -Filter '*Suite.cpp') {
      $text = Get-Content -LiteralPath $file.FullName -Raw
      foreach ($part in ($text -split '(?m)^(?=TEST\()')) {
        if ($part -match '^TEST\((GoldenRender|Integration),\s*(\w+)\)') { $script:bodies["$($Matches[1]).$($Matches[2])"] = $part }
      }
    }
  }

  It 'takes them out of the pairs and loses no test' {
    $plan = Split-TestList -Tests 'S.A', 'S.B', 'S.C' -Alone 'S.B', 'S.NotSelected'
    $plan.Alone | Should -Be 'S.B'
    $plan.Shared | Should -Be 'S.A', 'S.C'
    (Split-TestList -Tests 'S.A' -Alone 'S.B').Alone.Count | Should -Be 0
  }

  It 'names tests that exist' {
    $script:bodies.Count | Should -BeGreaterThan 300
    foreach ($name in $script:alone) { $script:bodies.ContainsKey($name) | Should -BeTrue -Because "$name must be a test" }
  }

  It 'holds every test that raises a window or takes the cursor' {
    $needs = @($script:bodies.Keys | Where-Object { $script:bodies[$_] -match 'glfwFocusWindow|glfw[GS]etCursorPos|Control::Look\b|GLFW_CURSOR_DISABLED' })
    ($needs | Sort-Object) | Should -Be ($script:alone | Sort-Object)
  }
}
