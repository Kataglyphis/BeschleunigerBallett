#requires -Version 7.0
# The hub's Invoke-CmakeProductBuild.ps1 runs the steps from Build-Windows.config.psd1; see third_party/ANTfrastructure/docs/cmake-product-build.md.
[CmdletBinding()]
param(
  [string[]]$Configurations = @('all'),
  [switch]$SkipFormat,
  # Rewrite instead of only reporting drift; off by default, a repo-wide sweep collides with work in flight.
  [switch]$ApplyFormat,
  [switch]$SkipTidy,
  [switch]$SkipTests,
  [switch]$SkipPerfTests,
  [switch]$SkipMsix,
  [switch]$SkipBuild,
  [switch]$VerboseBuild,
  [int]$ParallelJobs = 0,
  [switch]$DisableSccache,
  # WebDAV: a given value beats the variable the driver reads, WEBDAV_HOSTNAME, _USERNAME, _PASSWORD, REMOTE_BASE_PATH and WEBDAV_LOCAL_BASE_PATH.
  [string]$WebDavHostname,
  [string]$WebDavUsername,
  [string]$WebDavPassword,
  [string]$RemoteBasePath,
  [string]$LocalAssetsFolder,
  # amd64 (x64) or arm64, empty takes the image's; see third_party/ANTfrastructure/docs/windows-cross-builds.md
  [string]$TargetArch = '',
  # Release also builds the commit suite and stages it in dist\windows-<arch>-tests for the arm64 run job (hub CON43).
  [switch]$StageTests,
  # Holds each clang-cl build's own warnings at scripts/linux/warning-census.txt, lane windows-<arch>-<configuration>.
  [switch]$WarningCensus
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot 'Resolve-BuildModule.ps1')
# At the top level, so the driver's Get-Command finds the hooks.
Import-Module (Join-Path $PSScriptRoot 'modules' 'Ballett.BuildHooks.psm1') -DisableNameChecking
$driver = Join-Path (Get-BuildModuleSearchRoot)[0] '..' 'build' 'Invoke-CmakeProductBuild.ps1'
# The driver reads WebDAV only from the environment; a value given here holds for this run, and the caller's session gets its own back.
$webDavVariables = [ordered]@{
  WebDavHostname = 'WEBDAV_HOSTNAME'; WebDavUsername = 'WEBDAV_USERNAME'; WebDavPassword = 'WEBDAV_PASSWORD'
  RemoteBasePath = 'REMOTE_BASE_PATH'; LocalAssetsFolder = 'WEBDAV_LOCAL_BASE_PATH'
}
$forward = @{} + $PSBoundParameters
$saved = @{}
foreach ($name in @($webDavVariables.Keys | Where-Object { $forward.ContainsKey($_) })) {
  $saved[$webDavVariables[$name]] = [Environment]::GetEnvironmentVariable($webDavVariables[$name])
  [Environment]::SetEnvironmentVariable($webDavVariables[$name], [string]$forward[$name])
  $forward.Remove($name)
}
try {
  & $driver -RepoRoot (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) @forward
  $code = $LASTEXITCODE
} finally {
  foreach ($variable in $saved.Keys) { [Environment]::SetEnvironmentVariable($variable, $saved[$variable]) }
}
exit $code
