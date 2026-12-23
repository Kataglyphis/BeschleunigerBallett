#requires -Version 7.0
# Build-Windows.ps1 over a stub driver: the WebDAV parameters reach it as the variables it reads, not as parameters; no WebDAV server runs.
BeforeAll {
  $script:variables = 'WEBDAV_HOSTNAME', 'WEBDAV_USERNAME', 'WEBDAV_PASSWORD', 'REMOTE_BASE_PATH', 'WEBDAV_LOCAL_BASE_PATH'
  # Build-FakeCheckout: the wrapper and its bootstrap in a checkout whose hub driver records the environment and the arguments.
  function Build-FakeCheckout {
    $root = Join-Path $TestDrive ([guid]::NewGuid().ToString('N'))
    $windows = Join-Path $root 'scripts' 'windows'
    $build = Join-Path $root 'third_party' 'ANTfrastructure' 'windows' 'scripts' 'build'
    New-Item -ItemType Directory -Force -Path (Join-Path $windows 'modules'), $build, (Join-Path $build '..' 'modules') | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '..' 'Build-Windows.ps1'), (Join-Path $PSScriptRoot '..' 'Resolve-BuildModule.ps1') -Destination $windows
    Set-Content -LiteralPath (Join-Path $windows 'modules' 'Ballett.BuildHooks.psm1') -Value 'function Get-BallettStub { }'
    $driver = @'
param([string]$RepoRoot, [Parameter(ValueFromRemainingArguments)]$Rest)
$seen = [ordered]@{ Args = @($Rest | ForEach-Object { "$_" }) }
foreach ($name in 'WEBDAV_HOSTNAME', 'WEBDAV_USERNAME', 'WEBDAV_PASSWORD', 'REMOTE_BASE_PATH', 'WEBDAV_LOCAL_BASE_PATH') {
  $seen[$name] = [Environment]::GetEnvironmentVariable($name)
}
$seen | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $RepoRoot 'seen.json')
exit 3
'@
    Set-Content -LiteralPath (Join-Path $build 'Invoke-CmakeProductBuild.ps1') -Value $driver
    return $root
  }
}

Describe 'Build-Windows.ps1 WebDAV parameters' {
  BeforeEach {
    $script:before = @{}
    foreach ($name in $script:variables) { $script:before[$name] = [Environment]::GetEnvironmentVariable($name) }
  }
  AfterEach {
    foreach ($name in $script:variables) { [Environment]::SetEnvironmentVariable($name, $script:before[$name]) }
    # Each checkout's stub hooks stay loaded otherwise, and no later suite could mock the real module.
    Get-Module Ballett.BuildHooks -All | Remove-Module -Force
  }

  It 'hands each given value to the driver as its variable, beats a set variable, and forwards the other parameters' {
    $root = Build-FakeCheckout
    [Environment]::SetEnvironmentVariable('WEBDAV_HOSTNAME', 'env-host')
    [Environment]::SetEnvironmentVariable('WEBDAV_USERNAME', 'env-user')
    & (Join-Path $root 'scripts' 'windows' 'Build-Windows.ps1') -WebDavHostname 'param-host' -WebDavPassword 'param-pass' `
      -RemoteBasePath '/remote' -LocalAssetsFolder 'C:\assets' -SkipTidy
    $LASTEXITCODE | Should -Be 3
    $seen = Get-Content -LiteralPath (Join-Path $root 'seen.json') -Raw | ConvertFrom-Json
    $seen.WEBDAV_HOSTNAME | Should -Be 'param-host'
    $seen.WEBDAV_USERNAME | Should -Be 'env-user'
    $seen.WEBDAV_PASSWORD | Should -Be 'param-pass'
    $seen.REMOTE_BASE_PATH | Should -Be '/remote'
    $seen.WEBDAV_LOCAL_BASE_PATH | Should -Be 'C:\assets'
    $seen.Args | Should -Contain '-SkipTidy:'
    ($seen.Args -join ' ') | Should -Not -Match 'WebDav|RemoteBasePath|LocalAssetsFolder|param-pass'
  }

  It 'gives the caller its own variables back, set or unset, once the driver returns' {
    $root = Build-FakeCheckout
    [Environment]::SetEnvironmentVariable('WEBDAV_HOSTNAME', 'env-host')
    [Environment]::SetEnvironmentVariable('WEBDAV_PASSWORD', $null)
    & (Join-Path $root 'scripts' 'windows' 'Build-Windows.ps1') -WebDavHostname 'param-host' -WebDavPassword 'param-pass'
    [Environment]::GetEnvironmentVariable('WEBDAV_HOSTNAME') | Should -Be 'env-host'
    [Environment]::GetEnvironmentVariable('WEBDAV_PASSWORD') | Should -BeNullOrEmpty
  }

  It 'leaves the environment alone when no WebDAV parameter is given' {
    $root = Build-FakeCheckout
    [Environment]::SetEnvironmentVariable('WEBDAV_HOSTNAME', 'env-host')
    & (Join-Path $root 'scripts' 'windows' 'Build-Windows.ps1')
    $seen = Get-Content -LiteralPath (Join-Path $root 'seen.json') -Raw | ConvertFrom-Json
    $seen.WEBDAV_HOSTNAME | Should -Be 'env-host'
    @($seen.Args | Where-Object { $_ }).Count | Should -Be 0
  }
}
