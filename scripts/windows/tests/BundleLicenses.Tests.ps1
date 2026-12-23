#requires -Version 7.0
# Runs the PostBundle hook on a small bundle with the hub's real check; the hub's driver compares the bundle with every package.
BeforeAll {
  $hub = Join-Path $PSScriptRoot '../../../third_party/ANTfrastructure/windows/scripts'
  Import-Module (Join-Path $hub 'modules/WindowsMsiLicense.Common.psm1') -Global -DisableNameChecking -ErrorAction Stop
  # The harness has a Describe and an It of its own, so only the named functions come in.
  Import-Module (Join-Path $hub 'tests/TestHarness.psm1') -Function Get-TestPython, Write-TestFileTree -ErrorAction Stop
  Import-Module (Join-Path $PSScriptRoot '../modules/Ballett.BuildHooks.psm1') -Force -DisableNameChecking
  $script:python = Get-TestPython
  $licenses = 'share/licenses/BeschleunigerBallett'
  # Installed text -> the source it must equal.
  $script:texts = [ordered]@{
    "$licenses/LICENSE" = 'work/LICENSE'
    'Resources/Models/crytek-sponza/CC-BY-3.0.txt' = 'work/licenses/CC-BY-3.0.txt'
    'Resources/Models/crytek-sponza/crytek-sponza.NOTICE' = 'work/licenses/crytek-sponza.NOTICE'
    "$licenses/third_party/gsl/LICENSE" = 'build/_deps/gsl-src/LICENSE'
    "$licenses/third_party/abseil/LICENSE" = 'build/_deps/abseil-cpp-src/LICENSE'
    "$licenses/cargo/manifest.json" = 'build/cargo-licenses/manifest.json'
    "$licenses/cargo/cxx-1.0/LICENSE-MIT" = 'build/cargo-licenses/cxx-1.0/LICENSE-MIT'
    "$licenses/third_party/glfw/LICENSE.md" = 'work/third_party/GLFW/LICENSE.md'
    "$licenses/third_party/imgui-fonts/OFL-1.1.txt" = 'work/licenses/OFL-1.1.txt'
  }
}

Describe 'License texts of the bundle' {
  BeforeEach {
    $root = Join-Path $TestDrive ([guid]::NewGuid())
    $files = [ordered]@{ 'work/licenses/third-party-licenses.txt' = "glfw/LICENSE.md=third_party/GLFW/LICENSE.md`nimgui-fonts/OFL-1.1.txt=licenses/OFL-1.1.txt`n" }
    foreach ($text in $script:texts.Keys) { $files[$script:texts[$text]] = "text of $text"; $files["bundle/$text"] = "text of $text" }
    Write-TestFileTree -Root $root -Files $files
    $product = [pscustomobject]@{ Workspace = Join-Path $root 'work'; ProductRow = 'release'; Rows = @{ release = @{ BuildPath = Join-Path $root 'build' } } }
    $script:arguments = @{ Product = $product; Bundle = [pscustomobject]@{ Bundle = Join-Path $root 'bundle' } }
    # The real check; Linux names the interpreter python3.
    Mock -ModuleName Ballett.BuildHooks Assert-PackageLicenses { WindowsMsiLicense.Common\Assert-PackageLicenses -Path $Path -Text $Text -PythonPath $script:python *> $null }
  }

  It 'accepts a complete bundle, and refuses it for each text that is altered or missing' {
    $arguments = $script:arguments
    Assert-BallettBundleLicenses @arguments
    foreach ($text in $script:texts.Keys) {
      $path = Join-Path $arguments.Bundle.Bundle $text; $original = [IO.File]::ReadAllBytes($path)
      Set-Content -LiteralPath $path -Value 'other terms'
      { Assert-BallettBundleLicenses @arguments } | Should -Throw '*license verification failed*' -Because "$text is altered"
      Remove-Item -LiteralPath $path
      { Assert-BallettBundleLicenses @arguments } | Should -Throw '*license verification failed*' -Because "$text is missing"
      [IO.File]::WriteAllBytes($path, $original)
    }
  }

  It 'runs as the driver''s PostBundle hook' {
    $hooks = (Import-PowerShellDataFile -LiteralPath (Join-Path $PSScriptRoot '../Build-Windows.config.psd1')).Hooks
    $hooks.PostBundle | Should -Be 'Assert-BallettBundleLicenses'
    $hooks.HubModules | Should -Contain 'WindowsMsiLicense.Common'
  }
}
