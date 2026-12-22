#requires -Version 7.0
# The hooks Build-Windows.config.psd1 names for the hub's Invoke-CmakeProductBuild.ps1; hub calls resolve from Hooks.HubModules.

Set-StrictMode -Version Latest

# The regenerated WGSL Invoke-BallettSlangPrecompile proved, which Add-BallettStagedRuntime stages beside the source tests.
$script:VerifiedWgslOutputs = @()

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

# PostBundle: the bundle carries each source text byte for byte; the hub's driver compares its texts with every package.
function Assert-BallettBundleLicenses {
  param([Parameter(Mandatory)][pscustomobject]$Product, [Parameter(Mandatory)][pscustomobject]$Bundle)
  $workspace = $Product.Workspace
  $build = $Product.Rows[$Product.ProductRow].BuildPath
  $licenses = 'share/licenses/BeschleunigerBallett'
  $texts = [ordered]@{
    "$licenses/LICENSE" = Join-Path $workspace 'LICENSE'
    'Resources/Models/crytek-sponza/CC-BY-3.0.txt' = Join-Path $workspace 'licenses/CC-BY-3.0.txt'
    'Resources/Models/crytek-sponza/crytek-sponza.NOTICE' = Join-Path $workspace 'licenses/crytek-sponza.NOTICE'
    "$licenses/third_party/gsl/LICENSE" = Join-Path $build '_deps/gsl-src/LICENSE'
    "$licenses/third_party/abseil/LICENSE" = Join-Path $build '_deps/abseil-cpp-src/LICENSE'
    "$licenses/cargo" = Join-Path $build 'cargo-licenses'
  }
  # The same <component>/<file>=<source> mapping CMake installs from.
  foreach ($line in @(Get-Content -LiteralPath (Join-Path $workspace 'licenses/third-party-licenses.txt') | Where-Object { $_ })) {
    $installed, $source = $line -split '=', 2
    $texts["$licenses/third_party/$installed"] = Join-Path $workspace $source
  }
  Assert-PackageLicenses -Path $Bundle.Bundle -Text $texts
}

Export-ModuleMember -Function Invoke-BallettSlangPrecompile, Add-BallettStagedRuntime, Assert-BallettBundleLicenses
