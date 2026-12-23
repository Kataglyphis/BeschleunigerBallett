#requires -Version 7.0
# This checks the MSIX logo setting, not pixels in a built MSIX.
BeforeAll {
  function Assert-MsixLogo([System.Collections.IDictionary]$Settings) {
    if ($Settings.Msix.Logo -ne 'images/logo.png') { throw 'Expected the project logo' }
    if ($Settings.Msix.Contains('GenerateTransparentLogos')) { throw 'MSIX logo must not be transparent' }
  }
  $script:settings = Import-PowerShellDataFile -LiteralPath (Join-Path $PSScriptRoot '../Build-Windows.config.psd1')
}

Describe 'MSIX project logo wiring' {
  It 'passes the project logo to the shared packager, and rejects the former transparent logo option' {
    Assert-MsixLogo $script:settings
    $script:settings.Msix['GenerateTransparentLogos'] = $true
    { Assert-MsixLogo $script:settings } | Should -Throw 'MSIX logo must not be transparent'
  }
}
