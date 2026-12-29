#requires -Version 7.0

# This stages the settings' source list with the hub's copier; it does not cross-compile or execute the staged binaries.
BeforeAll {
    Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\tests\TestHarness.psm1') -Function Get-TestScriptCommands, Get-ScriptFunctionDefinition -ErrorAction Stop
    Import-Module (Join-Path $PSScriptRoot '..\..\..\third_party\ANTfrastructure\windows\scripts\modules\WindowsCrossBundle.Common.psm1') -DisableNameChecking -ErrorAction Stop
    $script:stage = (Import-PowerShellDataFile -LiteralPath (Join-Path $PSScriptRoot '..\Build-Windows.config.psd1')).StageTests
    function Assert-WgslEmissionWiring {
        param([Parameter(Mandatory)][string]$ScriptPath)
        foreach ($check in @(
            @{ Command = 'Get-SlangShaderManifest'; Text = 'manifestPath' }
            @{ Command = 'Join-Path'; Text = 'combined_$name' }
            @{ Command = 'Remove-Item'; Text = 'old -Force' }
            @{ Command = 'Copy-SlangPinnedWgslSnapshot'; Text = 'SnapshotRoot $snapshotRoot' }
            @{ Command = 'Assert-SlangWgslOutputsMatch'; Text = 'DestinationRoot $snapshotRoot' }
            @{ Command = 'Remove-Item'; Text = 'snapshotRoot -Recurse -Force' }
            @{ Command = 'New-Item'; Text = 'generated-wgsl' }
            @{ Command = 'Copy-Item'; Text = 'proof.Generated' }
        )) {
            $selected = @(Get-TestScriptCommands -ScriptPath $ScriptPath -Name $check.Command | Where-Object {
                $_.Extent.Text.Contains($check.Text)
            })
            if ($selected.Count -ne 1) { throw "Expected one $($check.Command) call with $($check.Text), found $($selected.Count)" }
        }
        $precompile = (Get-ScriptFunctionDefinition -ScriptPath $ScriptPath -FunctionName Invoke-BallettSlangPrecompile).ToString()
        $snapshotAt = $precompile.IndexOf('Copy-SlangPinnedWgslSnapshot -Mappings')
        $compilerAt = $precompile.IndexOf('& $compileSlangScript')
        $assertAt = $precompile.IndexOf('Assert-SlangWgslOutputsMatch -Mappings')
        if ($snapshotAt -lt 0 -or $compilerAt -le $snapshotAt -or $assertAt -le $compilerAt) {
            throw 'Expected the pinned WGSL snapshot before compilation and parity after compilation'
        }
    }
    function Invoke-StageSourceCopyFixture {
        param([Parameter(Mandatory)][string[]]$Directories, [Parameter(Mandatory)][string]$Root)
        $source = Join-Path $Root 'src'
        $files = [ordered]@{
            'Resources\ShadersSlang\build\spirv\fixture.spv' = 'compiled'
            'Resources\ShadersSlang\rasterizer\rasterizer.slang' = 'local'
            'Resources\Models\Dinosaurs\fixture.txt' = 'model'
            'Resources\Models\GltfTest\fixture.txt' = 'model'
            'Resources\Models\LanternMarket\fixture.txt' = 'model'
            'Resources\Models\ShadowTest\fixture.txt' = 'model'
            'Resources\Models\VikingRoom\fixture.txt' = 'model'
            'Resources\Models\crytek-sponza\fixture.txt' = 'model'
            'third_party\OxidANT\shaders\forward\forward.slang' = 'owned'
            'third_party\OxidANT\crates\assets\tests\assets\cube.glb' = 'fixture'
            'third_party\OxidANT\crates\render_core\tests\vectors\frustum_verdicts.json' = 'verdicts'
        }
        foreach ($loose in $script:stage.Files) { $files[$loose] = 'loose' }
        foreach ($rel in $files.Keys) {
            $path = Join-Path $source ($rel -replace '[\\/]', [IO.Path]::DirectorySeparatorChar)
            $null = New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path)
            [IO.File]::WriteAllText($path, $files[$rel])
        }
        $tests = Join-Path $Root 'tests'
        Copy-StagedTestSources -SourceRoot $source -Destination $tests -Directories $Directories -Files $script:stage.Files
        return $tests
    }
    function Get-StagedPath([string]$Root, [string]$Rel) { Join-Path $Root ($Rel -replace '[\\/]', [IO.Path]::DirectorySeparatorChar) }
}

Describe 'ARM64 staged shader source closure' {
    BeforeAll {
        $script:dirs = @($script:stage.Directories)
        function Get-Without([string]$Entry) {
            $left = @($script:dirs | Where-Object { $_ -ne $Entry })
            ($left.Count -lt $script:dirs.Count) | Should -Be $true
            return $left
        }
    }

    It 'keeps local and pinned Slang sources at their canonical paths' {
        $owner = Join-Path $PSScriptRoot '..\..\..\third_party\OxidANT\shaders\forward\forward.slang'
        (Test-Path -LiteralPath $owner -PathType Leaf) | Should -Be $true
        (Test-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\..\Resources\ShadersSlang\rasterizer\rasterizer.slang') -PathType Leaf) | Should -Be $true
        $stage = Invoke-StageSourceCopyFixture -Directories $script:dirs -Root (Join-Path $TestDrive 'control')
        (Get-Content -LiteralPath (Get-StagedPath $stage 'third_party\OxidANT\shaders\forward\forward.slang') -Raw) | Should -Be 'owned'
        (Get-Content -LiteralPath (Get-StagedPath $stage 'Resources\ShadersSlang\rasterizer\rasterizer.slang') -Raw) | Should -Be 'local'
        (Get-Content -LiteralPath (Get-StagedPath $stage 'Resources\ShadersSlang\build\spirv\fixture.spv') -Raw) | Should -Be 'compiled'
        (Test-Path -LiteralPath (Get-StagedPath $stage 'Resources\ShadersSlang\forward\forward.slang')) | Should -Be $false
        (Get-Content -LiteralPath (Get-StagedPath $stage 'Resources\Models\suzanne.obj') -Raw) | Should -Be 'loose'
    }

    It 'fails the source closure when the owner path is removed' {
        $stage = Invoke-StageSourceCopyFixture -Directories (Get-Without 'third_party/OxidANT/shaders') -Root (Join-Path $TestDrive 'mutant')
        (Test-Path -LiteralPath (Get-StagedPath $stage 'third_party\OxidANT\shaders\forward\forward.slang')) | Should -Be $false
    }

    It 'stages the glTF fixtures and frustum verdicts the CPU suites read from OxidANT' {
        $stage = Invoke-StageSourceCopyFixture -Directories $script:dirs -Root (Join-Path $TestDrive 'fixtures')
        (Get-Content -LiteralPath (Get-StagedPath $stage 'third_party\OxidANT\crates\assets\tests\assets\cube.glb') -Raw) | Should -Be 'fixture'
        (Get-Content -LiteralPath (Get-StagedPath $stage 'third_party\OxidANT\crates\render_core\tests\vectors\frustum_verdicts.json') -Raw) | Should -Be 'verdicts'
        $stage = Invoke-StageSourceCopyFixture -Directories (Get-Without 'third_party/OxidANT/crates/assets/tests/assets') -Root (Join-Path $TestDrive 'no-fixtures')
        (Test-Path -LiteralPath (Get-StagedPath $stage 'third_party\OxidANT\crates\assets\tests\assets\cube.glb')) | Should -Be $false
        $stage = Invoke-StageSourceCopyFixture -Directories (Get-Without 'third_party/OxidANT/crates/render_core/tests/vectors') -Root (Join-Path $TestDrive 'no-verdicts')
        (Test-Path -LiteralPath (Get-StagedPath $stage 'third_party\OxidANT\crates\render_core\tests\vectors\frustum_verdicts.json')) | Should -Be $false
    }

    It 'stages every font the editor loads, where the engine looks for it' {
        $loader = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\..\..\Src\shared\imgui\KataglyphisImGuiFonts.ixx') -Raw
        $names = @([regex]::Matches($loader, 'fontDir / "([^"]+\.ttf)"') | ForEach-Object { $_.Groups[1].Value })
        $names.Count | Should -Be 2
        $stage = Invoke-StageSourceCopyFixture -Directories $script:dirs -Root (Join-Path $TestDrive 'font')
        foreach ($name in $names) {
            $font = "third_party\IMGUI\misc\fonts\$name"
            (Test-Path -LiteralPath (Get-StagedPath (Join-Path $PSScriptRoot '..\..\..') $font) -PathType Leaf) | Should -Be $true
            (Get-Content -LiteralPath (Get-StagedPath $stage $font) -Raw) | Should -Be 'loose'
        }
    }

    It 'fails the source closure when only compiled Vulkan shaders are staged' {
        $mutant = @($script:dirs | ForEach-Object { if ($_ -eq 'Resources/ShadersSlang') { 'Resources/ShadersSlang/build' } else { $_ } })
        ($mutant -join '|') | Should -Not -Be ($script:dirs -join '|')
        $stage = Invoke-StageSourceCopyFixture -Directories $mutant -Root (Join-Path $TestDrive 'compiled-only')
        (Test-Path -LiteralPath (Get-StagedPath $stage 'Resources\ShadersSlang\rasterizer\rasterizer.slang')) | Should -Be $false
    }

    # This wiring check cannot prove slangc ran; the shared parity fixture and CI compiler do.
    It 'requires fresh WGSL parity before staging and rejects a removed proof' {
        $driver = Join-Path $PSScriptRoot '..\modules\Ballett.BuildHooks.psm1'
        Assert-WgslEmissionWiring -ScriptPath $driver
        $source = Get-Content -LiteralPath $driver -Raw
        $mutant = $source.Replace('Assert-SlangWgslOutputsMatch -Mappings', 'Write-Output -Mappings')
        ($mutant -ne $source) | Should -Be $true
        $path = Join-Path $TestDrive 'without-wgsl-proof.psm1'
        [IO.File]::WriteAllText($path, $mutant)
        $failure = $null
        try { Assert-WgslEmissionWiring -ScriptPath $path } catch { $failure = $_.Exception.Message }
        $failure | Should -Match 'Expected one Assert-SlangWgslOutputsMatch call'
        $mutant = $source.Replace('"combined_$name"', '"combined_*"')
        ($mutant -ne $source) | Should -Be $true
        [IO.File]::WriteAllText($path, $mutant)
        $failure = $null
        try { Assert-WgslEmissionWiring -ScriptPath $path } catch { $failure = $_.Exception.Message }
        $failure | Should -Match 'Expected one Join-Path call'

        $mutant = $source.Replace('-CombinedOutputDir $combinedOutputDir -DestinationRoot $snapshotRoot',
            '-CombinedOutputDir $combinedOutputDir -DestinationRoot $repoRoot')
        ($mutant -ne $source) | Should -Be $true
        [IO.File]::WriteAllText($path, $mutant)
        $failure = $null
        try { Assert-WgslEmissionWiring -ScriptPath $path } catch { $failure = $_.Exception.Message }
        $failure | Should -Match 'Expected one Assert-SlangWgslOutputsMatch call'
    }
}
