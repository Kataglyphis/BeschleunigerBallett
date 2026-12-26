#requires -Version 7.0

# Runs the real sweep with stand-ins for the Windows build and the Linux engine; no container starts.

Describe 'Test-AllConfigs' {
  BeforeAll {
    $repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
    Import-Module (Join-Path $repo 'third_party\ANTfrastructure\windows\scripts\tests\TestHarness.psm1') -Function Invoke-WithTestFunction -ErrorAction Stop
    $scripts = (New-Item -ItemType Directory -Force -Path (Join-Path $TestDrive 'scripts\windows')).FullName
    $null = New-Item -ItemType File -Force -Path (Join-Path $TestDrive 'scripts\linux\cmake-configure-build.sh')
    Copy-Item -LiteralPath (Join-Path $repo 'scripts\windows\Test-AllConfigs.ps1') -Destination $scripts
    Set-Content -LiteralPath (Join-Path $scripts 'Resolve-BuildModule.ps1') -Value ". '$(Join-Path $repo 'scripts\windows\Resolve-BuildModule.ps1')'"
    Set-Content -LiteralPath (Join-Path $scripts 'Build-Windows-Container.ps1') -Value "'a line of the Windows build'"
    $script:sweep = Join-Path $scripts 'Test-AllConfigs.ps1'
  }

  It 'ends with exit code <Code> when the TSan run does, whatever the two builds print' -ForEach @(@{ Code = 0 }, @{ Code = 3 }) {
    $state = @{ Code = $Code; Runs = [Collections.Generic.List[string]]::new() }
    $engine = {
      $State.Runs.Add($args -join ' ')
      # The sweep first asks the engine for a Linux container that says this.
      if ($args[-1] -eq 'linux-ok') { return 'linux-ok' }
      'a line of the TSan build'
      $global:LASTEXITCODE = $State.Code
    }
    Invoke-WithTestFunction -Name docker -FixtureState $state -Definition $engine -Body { & $sweep }

    $LASTEXITCODE | Should -Be $Code
    $state.Runs[-1] | Should -BeLike '*-e KATAGLYPHIS_IN_CONTAINER=1 *cmake-configure-build.sh *--preset linux-debug-tsan-clang *'
  }
}
