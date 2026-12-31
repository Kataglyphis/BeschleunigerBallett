#requires -Version 7.0

# These fixture verdicts cannot reproduce a GPU driver crash or prove its renderer root cause.
BeforeAll {
  Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\tests\TestHarness.psm1') -Function Get-ScriptFunctionDefinition -ErrorAction Stop
  . (Get-ScriptFunctionDefinition -ScriptPath (Join-Path $PSScriptRoot '..\Invoke-LavapipeTests.ps1') -FunctionName Get-TestOutcome, Wait-TestProcess, Write-TestResult, Select-TestPart, Restore-EnvironmentVariable)
}

Describe 'Lavapipe process and gtest evidence' {
  BeforeAll {
    $repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
    $script:fixtureDir = Join-Path $repoRoot ('logs\tests\lavapipe-verdict-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path $script:fixtureDir | Out-Null
    $script:json = Join-Path $script:fixtureDir 'result.json'
  }

  AfterAll {
    Remove-Item -LiteralPath $script:fixtureDir -Recurse -Force
  }

  It 'runs every test in exactly one part' {
    $tests = 1..10 | ForEach-Object { "Suite.Test$_" }
    $run = foreach ($part in 1..3) { Select-TestPart -Tests $tests -Part $part -Parts 3 }
    $run | Sort-Object | Should -Be ($tests | Sort-Object)
    Select-TestPart -Tests $tests -Part 1 -Parts 1 | Should -Be $tests
  }

  It 'refuses a part outside the split' {
    { Select-TestPart -Tests @('Suite.Test') -Part 4 -Parts 3 } | Should -Throw '*not one of 3*'
    { Select-TestPart -Tests @('Suite.Test') -Part 0 -Parts 3 } | Should -Throw '*not one of 3*'
  }

  It 'reports the raw process failure even without JSON' {
    $verdict = Get-TestOutcome -Json $script:json -ExitCode -1073741819
    $verdict.Status | Should -Be 'failed'
    $verdict.Reason | Should -Match 'process exited -1073741819'
    $verdict.JsonPresent | Should -Be $false
  }

  It 'fails a zero-exit process that did not write JSON' {
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $verdict.Status | Should -Be 'failed'
    $verdict.Reason | Should -Match 'JSON is missing'
  }

  It 'keeps a timeout distinct from a process exit' {
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 1 -TimedOut $true
    $verdict.Status | Should -Be 'failed'
    $verdict.Reason | Should -Match 'timed out'
  }

  It 'fails malformed JSON without losing the aggregate test verdict' {
    Set-Content -LiteralPath $script:json -Value '{broken' -Encoding UTF8
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $verdict.Status | Should -Be 'failed'
    $verdict.Reason | Should -Match 'could not be read'
    $verdict.JsonPresent | Should -Be $true
  }

  It 'fails JSON without a gtest case' {
    Set-Content -LiteralPath $script:json -Value '{"testsuites":[]}' -Encoding UTF8
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $verdict.Status | Should -Be 'failed'
  }

  It 'recognizes an assertion failure' {
    Set-Content -LiteralPath $script:json -Value '{"testsuites":[{"testsuite":[{"result":"COMPLETED","failures":[{"failure":"pixel mismatch"}]}]}]}' -Encoding UTF8
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $verdict.Status | Should -Be 'failed'
    $verdict.Reason | Should -Match 'assertion'
  }

  It 'recognizes a skipped case' {
    Set-Content -LiteralPath $script:json -Value '{"testsuites":[{"testsuite":[{"result":"SKIPPED"}]}]}' -Encoding UTF8
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $verdict.Status | Should -Be 'skipped'
  }

  It 'passes a completed case without failures' {
    Set-Content -LiteralPath $script:json -Value '{"testsuites":[{"testsuite":[{"result":"COMPLETED","failures":[]}]}]}' -Encoding UTF8
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $verdict.Status | Should -Be 'passed'
  }

  It 'counts validation output as a failure while retaining the process evidence' {
    $verdict = Get-TestOutcome -Json $script:json -ExitCode 0
    $counts = @{ passed = 0; failed = 0; skipped = 0 }
    $notPassed = [System.Collections.Generic.List[string]]::new()
    $clock = [Diagnostics.Stopwatch]::StartNew()
    Write-TestResult -Test 'GoldenRender.Fixture' -Verdict $verdict -Output @('VUID-fixture') -ExitCode 0 `
      -Json $script:json -Stdout 'stdout.txt' -Stderr 'stderr.txt' -Clock $clock -Counts $counts -NotPassed $notPassed 6>$null
    $counts.failed | Should -Be 1
    $counts.passed | Should -Be 0
    $notPassed.Count | Should -Be 1
    $notPassed[0] | Should -Match 'validation message in process output'
  }

  It 'kills and reaps a process after its test timeout' {
    $child = Start-Process -FilePath (Get-Process -Id $PID).Path `
      -ArgumentList @('-NoProfile', '-Command', 'Start-Sleep -Seconds 30') -NoNewWindow -PassThru
    try {
      $timedOut = Wait-TestProcess -Process $child -Test 'GoldenRender.Fixture' -TimeoutSeconds 1
      $timedOut | Should -Be $true
      $child.HasExited | Should -Be $true
    } finally {
      if (-not $child.HasExited) { $child.Kill($true); $null = $child.WaitForExit(10000) }
      $child.Dispose()
    }
  }
}

Describe 'Lavapipe run environment' {
  # The IBL cache folder is per run; an interactive shell must not keep it after the script.
  It 'removes a variable the run found unset' {
    $env:KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE = 'this run'
    Restore-EnvironmentVariable -Name 'KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE' -Value $null
    Test-Path -LiteralPath 'Env:KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE' | Should -Be $false
  }

  It 'puts back the value the caller had' {
    $env:KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE = 'this run'
    try {
      Restore-EnvironmentVariable -Name 'KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE' -Value 'the caller'
      $env:KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE | Should -Be 'the caller'
    } finally {
      Remove-Item -LiteralPath 'Env:KATAGLYPHIS_LAVAPIPE_ENV_FIXTURE' -ErrorAction SilentlyContinue
    }
  }
}
