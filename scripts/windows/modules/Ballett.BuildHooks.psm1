#requires -Version 7.0
# The hooks Build-Windows.config.psd1 names for the hub's Invoke-CmakeProductBuild.ps1; hub calls resolve from Hooks.HubModules.

Set-StrictMode -Version Latest

# The regenerated WGSL Invoke-BallettSlangPrecompile proved, which Add-BallettStagedRuntime stages beside the source tests.
$script:VerifiedWgslOutputs = @()

function Assert-MsixLicenseContents {
  param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)][string]$WorkspacePath, [Parameter(Mandatory)][string]$BuildPath)
  $licenses = 'share/licenses/BeschleunigerBallett'
  $texts = [ordered]@{
    "$licenses/LICENSE" = Join-Path $WorkspacePath 'LICENSE'
    'Resources/Models/crytek-sponza/CC-BY-3.0.txt' = Join-Path $WorkspacePath 'licenses/CC-BY-3.0.txt'
    'Resources/Models/crytek-sponza/crytek-sponza.NOTICE' = Join-Path $WorkspacePath 'licenses/crytek-sponza.NOTICE'
    "$licenses/third_party/gsl/LICENSE" = Join-Path $BuildPath '_deps/gsl-src/LICENSE'
    "$licenses/third_party/abseil/LICENSE" = Join-Path $BuildPath '_deps/abseil-cpp-src/LICENSE'
    "$licenses/cargo/manifest.json" = Join-Path $BuildPath 'cargo-licenses/manifest.json'
  }
  # The same <component>/<file>=<source> mapping CMake installs from.
  foreach ($line in @(Get-Content -LiteralPath (Join-Path $WorkspacePath 'licenses/third-party-licenses.txt') | Where-Object { $_ })) {
    $installed, $source = $line -split '=', 2
    $texts["$licenses/third_party/$installed"] = Join-Path $WorkspacePath $source
  }
  foreach ($entry in $texts.GetEnumerator()) {
    Assert-PackageLicense -Path $Path -Pattern $entry.Key -LicensePath $entry.Value
  }
}

# Slang's shaders before a configure that compiles them; under -StageTests the regenerated WGSL must match the pinned files.
function Invoke-BallettSlangPrecompile {
  param([Parameter(Mandatory)][pscustomobject]$Product, [Parameter(Mandatory)][pscustomobject]$Row)
  $context = $Product.Context
  $repoRoot = $Product.RepoRoot
  $compileSlangScript = Join-Path $repoRoot 'scripts\windows\Build-SlangShaders.ps1'
  if (-not (Test-Path $compileSlangScript)) {
    if ($Product.StageTests) { throw "Slang shader compile script not found: $compileSlangScript" }
    Write-BuildLogWarning -Context $context -Message "Slang shader compile script not found: $compileSlangScript"
    return
  }

  Write-BuildLog -Context $context -Message "Precompiling Slang shaders ($($Row.Name))"
  $snapshotRoot = $null
  if ($Product.StageTests) {
    $script:VerifiedWgslOutputs = @()
    $manifestPath = Join-Path $repoRoot 'Resources\ShadersSlang\shader-manifest.json'
    $wgslMappings = @((Get-SlangShaderManifest -Path $manifestPath).wgslMap)
    if ($wgslMappings.Count -eq 0) { throw "No WGSL destinations in $manifestPath" }
    $combinedOutputDir = Join-Path $repoRoot 'Resources\ShadersSlang\build'
    $snapshotRoot = Join-Path (Join-Path $repoRoot 'logs') ("wgsl-pinned-" + [guid]::NewGuid().ToString('N'))
    if (Test-Path -LiteralPath $snapshotRoot) { throw "WGSL snapshot root already exists: $snapshotRoot" }
  }
  try {
    if ($Product.StageTests) {
      Copy-SlangPinnedWgslSnapshot -Mappings $wgslMappings -DestinationRoot $repoRoot -SnapshotRoot $snapshotRoot
      # A skipped compiler cannot inherit prior outputs, but unrelated combined files stay cached.
      foreach ($mapping in $wgslMappings) {
        $name = [string]$mapping.out
        $old = Join-Path $combinedOutputDir "combined_$name"
        if (Test-Path -LiteralPath $old -PathType Leaf) { Remove-Item -LiteralPath $old -Force }
      }
    }
    & $compileSlangScript | Out-Host
    if ($Product.StageTests) {
      $script:VerifiedWgslOutputs = @(Assert-SlangWgslOutputsMatch -Mappings $wgslMappings `
        -CombinedOutputDir $combinedOutputDir -DestinationRoot $snapshotRoot)
      Write-BuildLog -Context $context -Message "Verified $($script:VerifiedWgslOutputs.Count) regenerated WGSL file(s) against the pinned precompile snapshot"
    }
  } finally {
    if ($snapshotRoot -and (Test-Path -LiteralPath $snapshotRoot)) {
      Remove-Item -LiteralPath $snapshotRoot -Recurse -Force
    }
  }
}

# The image's validation layer and the proved WGSL, beside the staged suites; returns what it copied.
function Add-BallettStagedRuntime {
  param([Parameter(Mandatory)][pscustomobject]$Product, [Parameter(Mandatory)][string]$TestsDir, [string[]]$SearchDirectory = @())
  # The target arch's layer lets Invoke-LavapipeTests.ps1 validate the Release suite; both images carry it (hub CON64).
  $layerSource = 'C:\runtime\vulkan-layers'
  $layerFiles = @('VkLayer_khronos_validation.dll', 'VkLayer_khronos_validation.json') | ForEach-Object { Join-Path $layerSource $_ }
  $missing = @($layerFiles | Where-Object { -not (Test-Path -LiteralPath $_ -PathType Leaf) })
  if ($missing.Count -gt 0) { throw "No $($Product.PackageArch) Vulkan validation layer in this image to stage: $($missing -join ', '); pull a :winamd64 or :winarm64 published on or after 2026-10-08" }
  $layerDir = New-Item -ItemType Directory -Force -Path (Join-Path $TestsDir 'vulkan-layers')
  Copy-Item -LiteralPath $layerFiles -Destination $layerDir
  if ($script:VerifiedWgslOutputs.Count -eq 0) { throw 'No verified WGSL emissions to stage with the source tests' }
  $generatedWgslDir = New-Item -ItemType Directory -Force -Path (Join-Path $TestsDir 'generated-wgsl')
  foreach ($proof in $script:VerifiedWgslOutputs) {
    Copy-Item -LiteralPath $proof.Generated -Destination (Join-Path $generatedWgslDir.FullName $proof.Name) -Force
  }
  return @($layerFiles | ForEach-Object { Join-Path $layerDir.FullName (Split-Path -Leaf $_) })
}

# The finished MSIX must carry every license text, byte for byte.
function Assert-BallettMsixLicenses {
  param([Parameter(Mandatory)][pscustomobject]$Product, [Parameter(Mandatory)][string]$Msix)
  Assert-MsixLicenseContents -Path $Msix -WorkspacePath $Product.Workspace -BuildPath $Product.Rows[$Product.ProductRow].BuildPath
}

Export-ModuleMember -Function Assert-MsixLicenseContents, Invoke-BallettSlangPrecompile, Add-BallettStagedRuntime, Assert-BallettMsixLicenses
