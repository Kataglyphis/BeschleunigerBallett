# The hub's Invoke-CmakeProductBuild.ps1 reads this; every key: third_party/ANTfrastructure/docs/cmake-product-build.md.
@{
  Build = @{
    WorkspaceRootEnv = 'WORKSPACE_PATH'
    LogDir = 'logs/windows'
    # One compiler-output log per build, which the warning census reads.
    BuildOutputLogDir = 'logs/windows'
    Order = @('clangcl-debug', 'clangcl-profile', 'clangcl-release')
    ProductRow = 'clangcl-release'
    # clangcl-profile only with -SkipPerfTests: its benchmarks run on the device; the aarch64 ASan runtime ships since 2026-10-03.
    CrossConfigurations = @('clangcl-debug', 'clangcl-profile', 'clangcl-release')
    CrossConfigureArgs = @('Corrosion', 'Vulkan')
    CriticalGates = @('Toolchain', 'Format', 'ClangTidy', 'Tests', 'Benchmarks')
    Toolchain = @{
      Tools = @{ cmake = @('--version'); ninja = @('--version') }
      Required = @('cmake', 'ninja')
    }
    # A running copy of the engine or its crash handler locks the files the build replaces.
    StopProcesses = @('BeschleunigerBallett', 'GraphicsEngine', 'WerFault')
    EarlyWebDavDownload = $true

    Configurations = @{
      'clangcl-debug' = @{
        BuildDir = 'build-clangcl-debug'
        BuildDirEnv = 'BUILD_DIR_CLANGCL'
        Preset = 'x64-ClangCL-Windows-Debug'
        PresetEnv = 'PRESET_CLANGCL_DEBUG'
        Configuration = 'Debug'
        CleanBuildRoot = $true
      }
      'clangcl-profile' = @{
        BuildDir = 'build-clangcl-profile'
        BuildDirEnv = 'BUILD_DIR_PROFILE'
        Preset = 'x64-ClangCL-Windows-Profile'
        PresetEnv = 'CLANG_PROFILE_PRESET'
        Configuration = 'RelWithDebInfo'
        CleanBuildRoot = $true
      }
      'clangcl-release' = @{
        BuildDir = 'build-clangcl-release'
        BuildDirEnv = 'BUILD_DIR_RELEASE'
        Preset = 'x64-ClangCL-Windows-Release'
        PresetEnv = 'PRESET_CLANGCL_RELEASE'
        Configuration = 'Release'
        CleanBuildRoot = $true
      }
    }
  }

  # The check gates since the 2026-10-06 sweep; -ApplyFormat rewrites with gersemi and clang-format.
  Format = @{ Mode = 'check' }

  # The hub's module-TU skip stays: one such TU peaks at ~10 GB in clang-tidy, past a 16 GB runner (BACKLOG).
  ClangTidy = @{ Row = 'clangcl-debug' }

  Tests = @{ Row = 'clangcl-debug' }

  Benchmarks = @{
    Row = 'clangcl-profile'
    Exe = 'perfTestSuite.exe'
    Args = @('--benchmark_out=results.json', '--benchmark_out_format=json')
  }

  # vulkan-1.dll is the GPU driver's, so the closure leaves it out.
  Bundle = @{
    ForbidBuildTimeFiles = $true
    PeHardening = $true
  }

  WarningCensus = @{ Census = 'scripts/linux/warning-census.txt' }

  # A cross build has no Debug tree to test in the container, so the Release one builds the commit and fuzz suites.
  StageTests = @{
    ConfigureArgs = @('-DBUILD_TESTING=ON', '-DKATAGLYPHIS_RELEASE_TESTS=ON')
    Suites = @(
      # Invoke-WindowsLane.ps1's GPU suites, plus the source checks; allowed_skips none, so any skip fails the run (CON292).
      @{
        Row = 'clangcl-release'; Exe = 'commitTestSuite.exe'; Kind = 'gtest'; Pdb = $true
        Args = @('--gtest_filter=-GoldenRender.*:Integration.*:BuildIntegrity.*'); AllowedSkips = @()
        MissingHint = 'KATAGLYPHIS_RELEASE_TESTS did not take'
      }
      # Exits non-zero when a benchmark cannot run; staged when clangcl-profile was built.
      @{ Row = 'clangcl-profile'; Exe = 'perfTestSuite.exe'; Kind = 'exitcode'; Args = @('--benchmark_min_time=0.05s') }
      @{
        Row = 'clangcl-release'; Exe = 'fuzzTestSuite.exe'; Kind = 'gtest'; AllowedSkips = @(); CrossOnly = $true
        MissingHint = 'KATAGLYPHIS_RELEASE_TESTS did not take'
      }
    )
    # The ASan suite cannot run in the container on a cross build; the runner supplies its debug CRT.
    DebugSuite = @{ Row = 'clangcl-debug'; Suite = 'commitTestSuite.exe'; Name = 'commitTestSuite-debug.exe' }
    # repoRoot() walks up to the first Resources/ShadersSlang, so the suites find what is staged here.
    Directories = @(
      'Resources/ShadersSlang'
      'Resources/Models/Dinosaurs'
      'Resources/Models/GltfTest'
      'Resources/Models/LanternMarket'
      'Resources/Models/ShadowTest'
      'Resources/Models/VikingRoom'
      'Resources/Models/crytek-sponza'
      'third_party/OxidANT/shaders'
      'third_party/OxidANT/crates/assets/tests/assets'
      'third_party/OxidANT/crates/render_core/tests/vectors'
    )
    # The loose models the perf suite parses, and the editor's two fonts: without them it draws a wider one, and its layout tests fail.
    Files = @(
      'Resources/Models/plane.obj', 'Resources/Models/plane.mtl', 'Resources/Models/suzanne.obj', 'Resources/Models/suzanne.mtl'
      'third_party/IMGUI/misc/fonts/Cousine-Regular.ttf', 'third_party/IMGUI/misc/fonts/Roboto-Medium.ttf'
    )
  }

  Msix = @{
    ManifestTemplate = 'scripts/windows/AppxManifest.xml.template'
    Logo = 'images/logo.png'
    # The MSIX version comes only from the repo-root VERSION.txt.
    VersionFile = 'VERSION.txt'
    Values = @{
      Name = 'BeschleunigerBallett'
      # STABLE FOREVER: the Identity an installed MSIX upgrades by; 1.7.0 shipped it as GraphicsEngine.
      Identity = 'GraphicsEngine'
      Publisher = 'CN=Jonas Heinle'
      MinVersion = '10.0.17763.0'
    }
    ValueEnv = @{
      Name = 'MSIX_PACKAGE_NAME'
      Identity = 'MSIX_IDENTITY_NAME'
      Publisher = 'MSIX_PUBLISHER'
      MinVersion = 'MSIX_MIN_VERSION'
    }
    ExeRelPath = 'bin/{Name}.exe'
    # Named like the CPack packages: <name>-<version>-Windows-<arch>.
    FileName = '{Name}-{VersionText}-Windows-{CpackArch}.msix'
    Tokens = @{
      '__MSIX_NAME__' = '{Name}'
      '__MSIX_IDENTITY__' = '{Identity}'
      '__MSIX_PUBLISHER__' = '{Publisher}'
      '__MSIX_VERSION__' = '{Version}'
      '__MSIX_ARCH__' = '{PackageArch}'
      '__MSIX_MIN_VERSION__' = '{MinVersion}'
      '__EXE_REL_PATH__' = '{ExeRelPath}'
      '__STORE_LOGO_REL__' = 'Assets/StoreLogo.png'
      '__LOGO150_REL__' = 'Assets/Square150x150Logo.png'
      '__LOGO44_REL__' = 'Assets/Square44x44Logo.png'
    }
  }

  Hooks = @{
    # Slang's shaders before each configure that compiles them; -StageTests also proves the WGSL snapshot.
    PreConfigure = @{ 'clangcl-debug' = 'Invoke-BallettSlangPrecompile'; 'clangcl-release' = 'Invoke-BallettSlangPrecompile' }
    PostBundle = 'Assert-BallettBundleLicenses'
    StageTests = 'Add-BallettStagedRuntime'
    HubModules = @('WindowsSlang.Common', 'WindowsMsiLicense.Common')
  }
}
