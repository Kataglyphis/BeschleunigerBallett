#requires -Version 7.0

# Runs the real script against temp dumps and budgets; two cases read the checked-in budget file.
BeforeAll {
  Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\tests\TestHarness.psm1') -Function New-TestDir, Remove-TestDir -ErrorAction Stop
}

Describe 'Test-GpuTimingBudget' {

  BeforeAll {
    $script:scriptPath = (Resolve-Path (Join-Path $PSScriptRoot '..\Test-GpuTimingBudget.ps1')).Path
    $script:repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
    $script:tmpDir = New-TestDir -Prefix 'gpu-timing-budget-test-'
    function New-JsonFile {
      param([string]$Name, [hashtable]$Content)
      $path = Join-Path $script:tmpDir $Name
      ($Content | ConvertTo-Json -Depth 6) | Set-Content -Path $path
      return $path
    }
    function New-Dump {
      param([string]$Name, [hashtable]$Passes, [bool]$Supported = $true, [int]$Frames = 30, [hashtable]$NestedIn)
      $content = @{ frames_measured = $Frames; timestamps_supported = $Supported; passes = $Passes }
      if ($NestedIn) { $content.nested_in = $NestedIn }
      return New-JsonFile -Name $Name -Content $content
    }
    # One workload, frame, holding the given host entries.
    function New-Budget {
      param([string]$Name, [hashtable]$Hosts)
      return New-JsonFile -Name $Name -Content @{ workloads = @{ frame = @{ test = 'GoldenRender.Fake'; hosts = $Hosts } } }
    }
    function Invoke-Budget {
      param([string]$TimingPath, [string]$BudgetPath, [string]$HostProfile = 'test-host', [string]$Workload, [string]$SuitePath)
      $scriptArgs = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $script:scriptPath,
        '-BudgetPath', $BudgetPath, '-HostProfile', $HostProfile)
      if ($TimingPath) { $scriptArgs += @('-TimingPath', $TimingPath) }
      if ($Workload) { $scriptArgs += @('-Workload', $Workload) }
      if ($SuitePath) { $scriptArgs += @('-SuitePath', $SuitePath) }
      $script:lastBudgetOutput = & pwsh @scriptArgs | Out-String
      return $LASTEXITCODE
    }
    # Main 8 of 10 ms (0.8), Post 2 (0.2).
    $script:passes = @{ Main = 8.0; Post = 2.0 }
    $script:checkedInBudget = Get-Content -LiteralPath (Join-Path $script:repoRoot 'Test\perf\baselines\gpu-timing-budgets.json') -Raw |
      ConvertFrom-Json -AsHashtable
  }

  AfterAll {
    Remove-TestDir -Path $script:tmpDir
  }

  It 'exits 0 when every budgeted pass is within its ms and share budget' {
    $dump = New-Dump -Name 'within-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'within-budget.json' -Hosts @{ 'test-host' = @{
          max_ms = @{ Main = 9.0; Post = 2.5 }; max_share = @{ Main = 0.85; Post = 0.25 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 0
  }

  It 'exits 1 when a pass exceeds its absolute budget' {
    $dump = New-Dump -Name 'slow-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'slow-budget.json' -Hosts @{ 'test-host' = @{ max_ms = @{ Main = 7.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 1
  }

  It 'exits 1 when a pass takes more of the frame than its share, whatever the host clock' {
    $dump = New-Dump -Name 'share-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'share-budget.json' -Hosts @{ 'test-host' = @{ max_share = @{ Post = 0.15 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 1
  }

  It 'divides a share by the top-level passes only, so a nested scope is not counted twice' {
    # Main 8 encloses Forward 7, and Post 2: Post takes 2 of 10 ms (0.2), not 2 of 17 (0.12).
    $dump = New-Dump -Name 'nested-dump.json' -Passes @{ Main = 8.0; Forward = 7.0; Post = 2.0 } -NestedIn @{ Forward = 'Main' }
    $budget = New-Budget -Name 'nested-budget.json' -Hosts @{ 'test-host' = @{ max_share = @{ Post = 0.15 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 1
    $roomy = New-Budget -Name 'nested-roomy-budget.json' -Hosts @{ 'test-host' = @{ max_share = @{ Post = 0.25; Forward = 0.75 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $roomy | Should -Be 0
  }

  It 'exits 1 when a budgeted pass is missing from the dump' {
    $dump = New-Dump -Name 'missing-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'missing-budget.json' -Hosts @{ 'test-host' = @{ max_ms = @{ Forward = 1.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 1
  }

  It 'exits 1 for a host profile the budget file does not have' {
    $dump = New-Dump -Name 'unknown-host-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'unknown-host-budget.json' -Hosts @{ 'other-host' = @{ max_ms = @{ Main = 9.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 1
  }

  It 'exits 2 when the device measured nothing' {
    $dump = New-Dump -Name 'unsupported-dump.json' -Passes @{} -Supported $false -Frames 0
    $budget = New-Budget -Name 'unsupported-budget.json' -Hosts @{ 'test-host' = @{ max_ms = @{ Main = 9.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 2
  }

  It 'exits 2 when the host profile budgets no pass' {
    $dump = New-Dump -Name 'empty-profile-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'empty-profile-budget.json' -Hosts @{ 'test-host' = @{ device = 'nothing budgeted' } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 2
  }

  It 'prints the build the host profile was measured on' {
    $dump = New-Dump -Name 'build-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'build-budget.json' -Hosts @{ 'test-host' = @{
          build = 'Debug with ASan'; max_ms = @{ Main = 9.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 0
    $script:lastBudgetOutput | Should -Match 'Budgeted build: Debug with ASan'
  }

  It 'prints the frame count and the frame time each as itself' {
    # 7 frames over Main 8 + Post 2 = 10 ms; the locale may write the decimal point as a comma.
    $dump = New-Dump -Name 'summary-dump.json' -Passes $script:passes -Frames 7
    $budget = New-Budget -Name 'summary-budget.json' -Hosts @{ 'test-host' = @{ max_ms = @{ Main = 9.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget | Should -Be 0
    $script:lastBudgetOutput | Should -Match "Workload 'frame', host profile 'test-host', 7 frames measured, 10[.,]0000 ms over"
  }

  It 'exits 1 for a workload the budget file does not have' {
    $dump = New-Dump -Name 'unknown-workload-dump.json' -Passes $script:passes
    $budget = New-Budget -Name 'unknown-workload-budget.json' -Hosts @{ 'test-host' = @{ max_ms = @{ Main = 9.0 } } }
    Invoke-Budget -TimingPath $dump -BudgetPath $budget -Workload 'post-chain' | Should -Be 1
    $script:lastBudgetOutput | Should -Match "workload 'post-chain' is not in"
  }

  It 'runs the workload''s own test when given no dump' {
    # A stand-in suite: it writes the dump the renderer would and records the filter it was given.
    $argsPath = Join-Path $script:tmpDir 'fake-suite-args.txt'
    $suite = Join-Path $script:tmpDir 'fake-suite.ps1'
    @(
      "Set-Content -LiteralPath '$argsPath' -Value (`$args -join ' ')",
      "@{ frames_measured = 2; timestamps_supported = `$true; passes = @{ Main = 8.0; Post = 2.0 } } | ConvertTo-Json | Set-Content -LiteralPath `$env:KATAGLYPHIS_GPU_TIMING_JSON",
      'exit 0'
    ) | Set-Content -LiteralPath $suite
    $budget = New-JsonFile -Name 'suite-budget.json' -Content @{ workloads = @{
        'post-chain' = @{ test = 'GoldenRender.PostChainStandIn'; hosts = @{ 'test-host' = @{ max_ms = @{ Main = 9.0 } } } } } }
    Invoke-Budget -BudgetPath $budget -Workload 'post-chain' -SuitePath $suite | Should -Be 0
    (Get-Content -LiteralPath $argsPath -Raw).Trim() | Should -Be '--gtest_filter=GoldenRender.PostChainStandIn'
  }

  It 'names the build of every checked-in host profile, since ASan alone slows llvmpipe 7-9 times' {
    $workloads = $script:checkedInBudget.workloads
    $workloads.Count | Should -BeGreaterThan 0
    $unnamed = @(foreach ($name in $workloads.Keys) {
        $hosts = $workloads[$name].hosts
        $hosts.Count | Should -BeGreaterThan 0
        $hosts.Keys | Where-Object { -not $hosts[$_]['build'] } | ForEach-Object { "$name/$_" }
      })
    ($unnamed -join ', ') | Should -Be ''
  }

  It 'names a GoldenRender test the suites define in every checked-in workload' {
    $sources = Get-ChildItem -LiteralPath (Join-Path $script:repoRoot 'Test\commit\VulkanEngine') -Filter '*.cpp' |
      ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }
    $defined = @($sources | ForEach-Object { [regex]::Matches($_, 'TEST\(GoldenRender,\s*(\w+)\)') } |
      ForEach-Object { 'GoldenRender.' + $_.Groups[1].Value })
    $workloads = $script:checkedInBudget.workloads
    $undefined = @($workloads.Keys | Where-Object { $workloads[$_]['test'] -notin $defined } |
      ForEach-Object { "${_}: $($workloads[$_]['test'])" })
    ($undefined -join ', ') | Should -Be ''
  }

  It 'budgets the histogram, bloom and SSAO in every host profile of the post-chain workload' {
    $hosts = $script:checkedInBudget.workloads['post-chain'].hosts
    $hosts.Count | Should -BeGreaterThan 0
    $missing = @(foreach ($hostName in $hosts.Keys) {
        foreach ($pass in @('Histogram', 'Bloom', 'Ssao')) {
          foreach ($section in @('max_ms', 'max_share')) {
            if (-not $hosts[$hostName][$section].ContainsKey($pass)) { "$hostName/$section/$pass" }
          }
        }
      })
    ($missing -join ', ') | Should -Be ''
  }

  It 'budgets only passes the renderer exports, in every checked-in host profile' {
    $source = Get-Content -LiteralPath (Join-Path $script:repoRoot 'Src\GraphicsEngineVulkan\renderer\GUIRendererSharedVars.ixx') -Raw
    $table = [regex]::Match($source, 'GPU_TIMED_PASS_EXPORT_NAMES\s*=\s*std::to_array<[^>]*>\s*\(\{([^}]*)\}\)')
    $table.Success | Should -Be $true
    $exported = @([regex]::Matches($table.Groups[1].Value, '"([^"]+)"') | ForEach-Object { $_.Groups[1].Value })
    $workloads = $script:checkedInBudget.workloads
    $workloads.Count | Should -BeGreaterThan 0
    $unknown = @(foreach ($workload in $workloads.Values) {
        foreach ($hostBudget in $workload.hosts.Values) {
          foreach ($section in @('max_ms', 'max_share')) {
            if ($hostBudget.ContainsKey($section)) { $hostBudget[$section].Keys | Where-Object { $_ -notin $exported } }
          }
        }
      })
    ($unknown -join ', ') | Should -Be ''
  }
}
