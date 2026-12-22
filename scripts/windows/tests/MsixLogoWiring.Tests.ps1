#requires -Version 7.0
# This checks the MSIX wiring and license payload, not pixels in a built MSIX.
BeforeAll {
  Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\tests\TestHarness.psm1') `
    -Function ConvertTo-TestScriptAst, Get-TestAstCommands, Get-TestCommandArguments, Get-ScriptFunctionDefinition, `
    Assert-Throws, New-TestZipFile, New-TestDir, Remove-TestDir -ErrorAction Stop
  Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\modules\WindowsMsiLicense.Common.psm1') -ErrorAction Stop
  function Assert-MsixSource([System.Collections.IDictionary]$Settings, [System.Management.Automation.Language.Ast]$Ast) {
    if ($Settings.Msix.Logo -ne 'images/logo.png') { throw 'Expected the project logo' }
    if ($Settings.Msix.Contains('GenerateTransparentLogos')) { throw 'MSIX logo must not be transparent' }
    if ($Settings.Hooks.MsixVerify -ne 'Assert-BallettMsixLicenses') { throw 'MSIX must be checked after packaging' }
    $checks = @(Get-TestAstCommands -Ast $Ast -Name 'Assert-MsixLicenseContents')
    if ($checks.Count -ne 1) { throw 'MSIX must be checked after packaging' }
    $bindings = Get-TestCommandArguments -Command $checks[0]
    if ($bindings.Path -ne '$Msix' -or $bindings.WorkspacePath -ne '$Product.Workspace' -or $bindings.BuildPath -ne '$Product.Rows[$Product.ProductRow].BuildPath') {
      throw 'MSIX license check must use the finished artifact, project sources and release build'
    }
  }
}

Describe 'MSIX project logo wiring' {
  BeforeAll {
    $script:settingsPath = Join-Path $PSScriptRoot '..\Build-Windows.config.psd1'
    $script:settingsText = Get-Content -LiteralPath $script:settingsPath -Raw
    $script:hooksPath = Join-Path $PSScriptRoot '..\modules\Ballett.BuildHooks.psm1'
    $script:hooks = Get-Content -LiteralPath $script:hooksPath -Raw
    function ConvertFrom-SettingsText([string]$Text) {
      $path = Join-Path $TestDrive ([guid]::NewGuid().ToString('N') + '.psd1')
      [IO.File]::WriteAllText($path, $Text)
      return Import-PowerShellDataFile -LiteralPath $path
    }
  }

  It 'passes the project logo to the shared packager' {
    Assert-MsixSource -Settings (ConvertFrom-SettingsText $script:settingsText) -Ast (ConvertTo-TestScriptAst -Text $script:hooks)
  }

  It 'rejects the former transparent logo option' {
    $mutant = $script:settingsText.Replace("Logo = 'images/logo.png'", "Logo = 'images/logo.png'`n    GenerateTransparentLogos = `$true")
    if ($mutant -eq $script:settingsText) { throw 'transparent logo mutation did not apply' }
    Assert-Throws -Body { Assert-MsixSource -Settings (ConvertFrom-SettingsText $mutant) -Ast (ConvertTo-TestScriptAst -Text $script:hooks) } -MessagePattern 'transparent'
  }

  # The driver makes MSIX packaging a critical step itself (hub CmakeProductBuild.Tests.ps1); this checks what runs after it.
  It 'checks the finished MSIX through the MsixVerify hook' {
    $settings = ConvertFrom-SettingsText $script:settingsText
    Assert-MsixSource -Settings $settings -Ast (ConvertTo-TestScriptAst -Text $script:hooks)
    $call = 'Assert-MsixLicenseContents -Path $Msix -WorkspacePath $Product.Workspace -BuildPath $Product.Rows[$Product.ProductRow].BuildPath'
    Assert-Throws -Body { Assert-MsixSource -Settings $settings -Ast (ConvertTo-TestScriptAst -Text ($script:hooks.Replace($call, "Write-Output 'removed'"))) } -MessagePattern 'MSIX must be checked'
    $unhooked = $script:settingsText.Replace("MsixVerify = 'Assert-BallettMsixLicenses'", "MsixVerify = 'Write-Output'")
    if ($unhooked -eq $script:settingsText) { throw 'hook mutation did not apply' }
    Assert-Throws -Body { Assert-MsixSource -Settings (ConvertFrom-SettingsText $unhooked) -Ast (ConvertTo-TestScriptAst -Text $script:hooks) } -MessagePattern 'MSIX must be checked'
  }

  It 'rejects each missing or altered original license in a real ZIP-shaped MSIX' {
    $workspace = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
    . (Get-ScriptFunctionDefinition -ScriptPath $script:hooksPath -FunctionName 'Assert-MsixLicenseContents')
    $dir = New-TestDir -Prefix 'ballett-msix-license-'
    $build = Join-Path $dir 'build'
    $licenses = 'share/licenses/BeschleunigerBallett'
    $members = [ordered]@{
      "$licenses/LICENSE" = (Join-Path $workspace 'LICENSE')
      'Resources/Models/crytek-sponza/CC-BY-3.0.txt' = (Join-Path $workspace 'licenses/CC-BY-3.0.txt')
      'Resources/Models/crytek-sponza/crytek-sponza.NOTICE' = (Join-Path $workspace 'licenses/crytek-sponza.NOTICE')
      "$licenses/third_party/gsl/LICENSE" = (Join-Path $build '_deps/gsl-src/LICENSE')
      "$licenses/third_party/abseil/LICENSE" = (Join-Path $build '_deps/abseil-cpp-src/LICENSE')
      "$licenses/cargo/manifest.json" = (Join-Path $build 'cargo-licenses/manifest.json')
    }
    foreach ($line in @(Get-Content -LiteralPath (Join-Path $workspace 'licenses/third-party-licenses.txt') | Where-Object { $_ })) {
      $installed, $text = $line -split '=', 2
      $members["$licenses/third_party/$installed"] = Join-Path $workspace $text
    }
    try {
      foreach ($generated in 'gsl', 'abseil', 'cargo') {
        $path = @($members.Values | Where-Object { $_.StartsWith($build) -and $_.Contains($generated) })[0]
        New-Item -ItemType Directory -Force -Path (Split-Path $path -Parent) | Out-Null
        [IO.File]::WriteAllText($path, "$generated text")
      }
      $full = Join-Path $dir 'full.msix'
      New-TestZipFile -Path $full -Member $members -FileValues
      Assert-MsixLicenseContents -Path $full -WorkspacePath $workspace -BuildPath $build
      $altered = Join-Path $dir 'altered.txt'
      [IO.File]::WriteAllText($altered, 'incorrect text')
      $sampled = @($members.Keys)[0..5] + @("$licenses/third_party/imgui/LICENSE.txt", "$licenses/third_party/imgui-fonts/OFL-1.1.txt")
      foreach ($name in $sampled) {
        $partial = [ordered]@{}
        foreach ($key in $members.Keys) { if ($key -ne $name) { $partial[$key] = $members[$key] } }
        $broken = Join-Path $dir ([guid]::NewGuid().ToString() + '.msix')
        New-TestZipFile -Path $broken -Member $partial -FileValues
        Assert-Throws -Body { Assert-MsixLicenseContents -Path $broken -WorkspacePath $workspace -BuildPath $build } -MessagePattern 'package license batch verification failed'
        $partial[$name] = $altered
        $changed = Join-Path $dir ([guid]::NewGuid().ToString() + '.msix')
        New-TestZipFile -Path $changed -Member $partial -FileValues
        Assert-Throws -Body { Assert-MsixLicenseContents -Path $changed -WorkspacePath $workspace -BuildPath $build } -MessagePattern 'package license batch verification failed'
      }
    } finally { Remove-TestDir -Path $dir }
  }
}
