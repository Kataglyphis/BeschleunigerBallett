#requires -Version 7.0
# Compare-RendererPixels.ps1 - structural, not pixel-exact: two pipelines draw one view. Exit 2 = nothing checked.

[CmdletBinding()]
param(

    [string]$RepoRoot = (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)),
    [string]$OutDir = (Join-Path ([IO.Path]::GetTempPath()) 'kataglyphis-pixels'),
    [int]$Width = 1200,
    [int]$Height = 768,
    # FILE#NAME: a saved view's camera and sun instead of the golden's view; a relative FILE counts from the repo root.
    [string]$View = '',
    [switch]$SkipCpp,
    [switch]$SkipRust,
    [switch]$ValidationOnly
)

$ErrorActionPreference = 'Stop'
$exitCode = 0
# Rooted: the captures run from the repo root and from OxidANT's directory.
if ($View -and -not [IO.Path]::IsPathRooted($View)) { $View = Join-Path $RepoRoot $View }

New-Item -ItemType Directory -Force $OutDir | Out-Null
Write-Host '=== Side-by-Side Pixel Comparison ===' -ForegroundColor Cyan
Write-Host "Resolution: ${Width}x${Height}" -ForegroundColor Cyan
Write-Host "Output dir: $OutDir" -ForegroundColor Cyan
Write-Host ''

# Get-FrameMetrics and Test-FrameStructure: GoldenMetrics.hpp's verdict, which compare-renderer-pixels.sh applies too.
. (Join-Path $PSScriptRoot 'Resolve-BuildModule.ps1')
Import-BuildModule 'Compare-Renderer.Common'

# Target paths (validation mode may override them)
$cppPng = Join-Path $OutDir 'cpp-vulkan.png'
$rustPng = Join-Path $OutDir 'rust-webgpu.png'
$cppMetrics = $null
$rustMetrics = $null

# Phase 0: validation-only mode (CI, no GPU)
if ($ValidationOnly) {
    Write-Host '== Validation-only mode (CI) ==' -ForegroundColor Cyan
    Write-Host 'Skipping GPU-dependent capture. Checking for pre-existing frames...' -ForegroundColor Yellow
    # An array even for one frame: Resolve-BuildModule.ps1 left strict mode on, where a lone file has no Count.
    $existingPngs = @(Get-ChildItem (Join-Path $OutDir '*.png') -ErrorAction SilentlyContinue)
    if ($existingPngs.Count -gt 0) {
        Write-Host "Found $($existingPngs.Count) existing frame(s) to validate." -ForegroundColor Green
        $cppCandidate = $existingPngs |
            Where-Object { $_.Name -match '^cpp-vulkan' -and $_.Name -notmatch 'delta|noise|golden-order|singletap' } |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        $rustCandidate = $existingPngs |
            Where-Object { $_.Name -match '^rust-webgpu' -and $_.Name -notmatch 'delta|noise|golden-order|singletap' } |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($cppCandidate) { $cppPng = $cppCandidate.FullName }
        if ($rustCandidate) { $rustPng = $rustCandidate.FullName }
    } else {
        Write-Host 'No existing frames found; validation will be skipped.' -ForegroundColor Yellow
    }
}

# Phase 1: C++/Vulkan frame capture
if (-not $SkipCpp -and -not $ValidationOnly) {
    Write-Host '== C++/Vulkan (golden harness, RendersNonBlankFrame) ==' -ForegroundColor Cyan

    $suite = Join-Path $RepoRoot 'build-clangcl-debug\commitTestSuite.exe'
    if (-not (Test-Path $suite)) {
        Write-Host 'WARNING: commitTestSuite.exe not found. Build clangcl-debug first.' -ForegroundColor Yellow
        Write-Host 'Skipping C++ capture.' -ForegroundColor Yellow
    } else {
        # The golden writes the frame it graded; a stale one would pass as this run's.
        Remove-Item -LiteralPath $cppPng -Force -ErrorAction SilentlyContinue
        $env:KATAGLYPHIS_GRADED_FRAME_PNG = $cppPng
        $env:KATAGLYPHIS_FRAME_VIEW = $View
        Push-Location $RepoRoot
        try {
            & $suite --gtest_filter=GoldenRender.RendersNonBlankFrame 2>&1 | Out-Null
            if ($LASTEXITCODE -ne 0) {
                Write-Host "WARNING: Frame capture test exited with code $LASTEXITCODE" -ForegroundColor Yellow
            }
        } finally {
            Pop-Location
            $env:KATAGLYPHIS_GRADED_FRAME_PNG = ''
            $env:KATAGLYPHIS_FRAME_VIEW = ''
        }

        if (Test-Path $cppPng) {
            Write-Host "C++ captured: $cppPng" -ForegroundColor Green
        } else {
            Write-Host 'C++ captured no frame (likely no GPU).' -ForegroundColor Yellow
        }
    }
} else {
    Write-Host '== C++/Vulkan (skipped) ==' -ForegroundColor Yellow
}

# Phase 2: Rust/WebGPU frame capture
if (-not $SkipRust -and -not $ValidationOnly) {
    Write-Host '== Rust/WebGPU (headless_render, same scene and view, 1200x768) ==' -ForegroundColor Cyan

    # Convert Dinosaurs OBJ -> glTF (shared helper, reuses cached version)
    $dinoGltf = Join-Path $OutDir 'dinosaurs.gltf'
    Convert-DinosaursObjToGltf -RepoRoot $RepoRoot -OutputGltf $dinoGltf
    # The golden's view, post and sun, so the means compare the renderers: frame_golden_view and the harness's settings.
    $goldenView = @('--eye', '0,6,26', '--yaw', '-90', '--pitch', '-10', '--fov', '45', '--near', '0.1', '--far', '150', '--plain-post', '--sun-size', '0')
    # The golden draws forward whatever the view's mode, so the mode comes after it.
    if ($View) { $goldenView += @('--view', $View, '--mode', 'forward') }
    # The golden's sky, KATAGLYPHIS_SKYBOX_DIR or the fetched cube; without one both renderers draw the procedural sky.
    $skybox = if ($env:KATAGLYPHIS_SKYBOX_DIR) { $env:KATAGLYPHIS_SKYBOX_DIR } else { 'Resources\Textures\Skybox\kloofendal_43d_clear_puresky' }
    if (-not [IO.Path]::IsPathRooted($skybox)) { $skybox = Join-Path $RepoRoot $skybox }
    if (Test-Path -LiteralPath $skybox -PathType Container) { $goldenView += @('--skybox', $skybox) }
    Push-Location (Join-Path $RepoRoot 'third_party\OxidANT')
    try {
        Write-Host '  Running headless_render example...'
        cargo run -p kataglyphis_webgpu_renderer --example headless_render --quiet -- $dinoGltf $rustPng $Width $Height @goldenView 2>$null | Out-Null
        if ($LASTEXITCODE -ne 0) {
            Write-Host "WARNING: headless_render exited with code $LASTEXITCODE" -ForegroundColor Yellow
        }
    } finally {
        Pop-Location
    }

    if (Test-Path $rustPng) {
        Write-Host "Rust captured: $rustPng" -ForegroundColor Green
    } else {
        Write-Host 'Rust captured no frame.' -ForegroundColor Yellow
    }
} else {
    Write-Host '== Rust/WebGPU (skipped) ==' -ForegroundColor Yellow
}

# Phase 3: metrics
Write-Host ''
Write-Host '=== Metrics ===' -ForegroundColor Cyan

$metricsTable = @()

$cppMetrics = Get-FrameMetrics -Path $cppPng
if ($cppMetrics) {
    $metricsTable += [PSCustomObject]@{ Renderer = 'C++/Vulkan'; Mean = $cppMetrics.mean; StdDev = $cppMetrics.stddev; Buckets = $cppMetrics.buckets; LitFraction = $cppMetrics.lit_fraction }
} else {
    Write-Host 'C++ frame not available.' -ForegroundColor Yellow
}

$rustMetrics = Get-FrameMetrics -Path $rustPng
if ($rustMetrics) {
    $metricsTable += [PSCustomObject]@{ Renderer = 'Rust/WebGPU'; Mean = $rustMetrics.mean; StdDev = $rustMetrics.stddev; Buckets = $rustMetrics.buckets; LitFraction = $rustMetrics.lit_fraction }
} else {
    Write-Host 'Rust frame not available.' -ForegroundColor Yellow
}

if ($metricsTable.Count -gt 0) {
    $metricsTable | Format-Table -Property Renderer, @{n='Mean Lum';e={'{0:N2}' -f $_.Mean}}, @{n='StdDev';e={'{0:N2}' -f $_.StdDev}}, Buckets, @{n='Lit%';e={'{0:N1}%' -f ($_.LitFraction * 100)}} -AutoSize | Out-Host
}

# Never report success on an empty run.
if (-not $cppMetrics -and -not $rustMetrics) {
    Write-Host ''
    Write-Host 'No frames were captured or found - nothing was checked.' -ForegroundColor Red
    Write-Host '=== PIXEL COMPARISON: NOTHING CHECKED (exit code 2) ===' -ForegroundColor Red
    exit 2
}

# Phase 4: structural assertions
Write-Host ''
Write-Host '=== Assertions ===' -ForegroundColor Cyan

if ($cppMetrics -and -not (Test-FrameStructure -Label 'C++' -Metrics $cppMetrics)) { $exitCode = 1 }
if ($rustMetrics -and -not (Test-FrameStructure -Label 'Rust' -Metrics $rustMetrics)) { $exitCode = 1 }

# Cross-renderer comparison (only when both frames are available)
if ($cppMetrics -and $rustMetrics) {
    Write-Host ''
    Write-Host '=== Cross-Renderer Comparison ===' -ForegroundColor Cyan

    $meanDiff = [Math]::Abs($cppMetrics.mean - $rustMetrics.mean)
    $stddevDiff = [Math]::Abs($cppMetrics.stddev - $rustMetrics.stddev)

    Write-Host "Mean luminance diff: $($meanDiff.ToString('N2')) (C++: $($cppMetrics.mean.ToString('N2')), Rust: $($rustMetrics.mean.ToString('N2')))"
    Write-Host "StdDev diff:         $($stddevDiff.ToString('N2'))"

    # GoldenMetrics.hpp's kRendererMeanRatioMin and Max: one view and one shading leave only driver differences.
    $ratio = if ($cppMetrics.mean -gt 0.0) { $rustMetrics.mean / $cppMetrics.mean } else { 10.0 }
    Write-Host "Mean luminance ratio (Rust/C++): $($ratio.ToString('N2'))"
    if ($ratio -lt 0.9 -or $ratio -gt 1.1) {
        Write-Host "FAIL Luminance ratio $($ratio.ToString('N2')) out of expected range [0.9, 1.1]." -ForegroundColor Red
        Write-Host "      This may indicate one renderer producing a blank or degenerate frame." -ForegroundColor Yellow
        $exitCode = 1
    } else {
        Write-Host "OK   Luminance ratio within tolerance." -ForegroundColor Green
    }
}

if ($ValidationOnly) {
    Write-Host ''
    Write-Host '=== Validation-Only Summary ===' -ForegroundColor Cyan
    if ($exitCode -eq 0) {
        Write-Host 'All available frames passed structural checks.' -ForegroundColor Green
    } else {
        Write-Host 'Validation found issues.' -ForegroundColor Red
    }
}

Write-Host ''
if ($exitCode -eq 0) {
    Write-Host '=== PIXEL COMPARISON PASSED ===' -ForegroundColor Green
} else {
    Write-Host "=== PIXEL COMPARISON FAILED (exit code $exitCode) ===" -ForegroundColor Red
}
exit $exitCode
