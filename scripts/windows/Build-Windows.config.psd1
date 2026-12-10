@{
  Build = @{
    WorkspaceRootEnv = 'WORKSPACE_PATH'
    LogDir = 'logs/windows'

    Configurations = @{
      'clangcl-debug' = @{
        BuildDir = 'build-clangcl-debug'
        BuildDirEnv = 'BUILD_DIR_CLANGCL'
        Preset = 'x64-ClangCL-Windows-Debug'
        PresetEnv = 'PRESET_CLANGCL_DEBUG'
      }
      'clangcl-profile' = @{
        BuildDir = 'build-clangcl-profile'
        BuildDirEnv = 'BUILD_DIR_PROFILE'
        Preset = 'x64-ClangCL-Windows-Profile'
        PresetEnv = 'CLANG_PROFILE_PRESET'
      }
      'clangcl-release' = @{
        BuildDir = 'build-clangcl-release'
        BuildDirEnv = 'BUILD_DIR_RELEASE'
        Preset = 'x64-ClangCL-Windows-Release'
        PresetEnv = 'PRESET_CLANGCL_RELEASE'
      }
    }
  }

  Msix = @{
    PackageNameDefault = 'BeschleunigerBallett'
    # STABLE FOREVER: the Identity an installed MSIX upgrades by; 1.7.0 shipped it as GraphicsEngine.
    IdentityNameDefault = 'GraphicsEngine'
    Publisher = 'CN=Jonas Heinle'
    # No Version key: the MSIX version comes only from the repo-root VERSION.txt.
    MinVersion = '10.0.17763.0'
    ManifestTemplate = 'scripts/windows/AppxManifest.xml.template'
  }

}
