// The 1.7.0 MSI started the program in bin\ and it found no shader: the resolver must go from the executable, not the cwd.

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "ScopedTempDir.hpp"
#include "ScopedWorkingDirectory.hpp"
#include "shared/util/InstallPaths.hpp"

import kataglyphis.shared.util.resource_paths;
import kataglyphis.vulkan.shader_helper;

namespace fs = std::filesystem;
using Kataglyphis::Shared::installRootsFromExecutable;
using Kataglyphis::Shared::perUserDirectory;
using Kataglyphis::Shared::resolveResourceRelativePathFrom;
using Kataglyphis::Shared::UserDirectoryEnvironment;
using Kataglyphis::Shared::UserDirectoryKind;
using Kataglyphis::TestSupport::ScopedWorkingDirectory;

namespace {

// The folders and files an install has, in a tree of its own.
class ScratchTree
{
  public:
    explicit ScratchTree(const char *name) : root_(name) {}

    [[nodiscard]] auto path(const fs::path &relative = {}) const -> fs::path
    { return relative.empty() ? root_.path() : root_.path() / relative; }
    void file(const fs::path &relative) const { antfrastructure::temp_files::write_file(path(relative), "x"); }
    void dir(const fs::path &relative) const
    {
        std::error_code error;
        fs::create_directories(path(relative), error);
    }

  private:
    Kataglyphis::TestSupport::ScopedTempDir root_;
};

auto firstRoot(const fs::path &executableDir) -> std::optional<fs::path>
{
    const std::vector<fs::path> roots = installRootsFromExecutable(executableDir);
    if (roots.empty()) { return std::nullopt; }
    return roots.front();
}

}// namespace

TEST(InstallPathsUnit, ThePackagesRootIsAboveBin)
{
    const ScratchTree tree("kat_install_bin");
    tree.dir("bin");
    tree.dir("Resources");
    const auto root = firstRoot(tree.path("bin"));
    ASSERT_TRUE(root.has_value());
    EXPECT_TRUE(fs::equivalent(*root, tree.path()));
}

TEST(InstallPathsUnit, AFlatCopyIsItsOwnRoot)
{
    const ScratchTree tree("kat_install_flat");
    tree.dir("Resources");
    const auto root = firstRoot(tree.path());
    ASSERT_TRUE(root.has_value());
    EXPECT_TRUE(fs::equivalent(*root, tree.path()));
}

// The .deb and AppImage launcher runs the program, or the bundled loader, from lib/<name>/.
TEST(InstallPathsUnit, ALinuxBundleRootIsTwoAboveItsLibraryFolder)
{
    const ScratchTree tree("kat_install_bundle");
    tree.dir("lib/beschleunigerballett");
    tree.dir("Resources");
    const auto root = firstRoot(tree.path("lib/beschleunigerballett"));
    ASSERT_TRUE(root.has_value());
    EXPECT_TRUE(fs::equivalent(*root, tree.path()));
}

TEST(InstallPathsUnit, BinsParentComesBeforeTheProgramsOwnFolder)
{
    const ScratchTree tree("kat_install_order");
    tree.dir("bin/Resources");
    tree.dir("Resources");
    const auto root = firstRoot(tree.path("bin"));
    ASSERT_TRUE(root.has_value());
    EXPECT_TRUE(fs::equivalent(*root, tree.path()));
}

TEST(InstallPathsUnit, AFolderWithoutResourcesIsNoRoot)
{
    const ScratchTree tree("kat_install_none");
    tree.dir("bin");
    EXPECT_TRUE(installRootsFromExecutable(tree.path("bin")).empty());
    EXPECT_TRUE(installRootsFromExecutable(std::nullopt).empty());
}

// The 1.7.0 crash: the cwd was bin\, so a cwd-first lookup missed what the installed tree held.
TEST(InstallPathsUnit, TheExecutablesTreeWinsOverTheWorkingDirectory)
{
    const ScratchTree installed("kat_install_exe_first");
    installed.file("Resources/Models/scene.obj");
    installed.dir("bin");
    const ScratchTree elsewhere("kat_install_exe_first_cwd");
    elsewhere.file("Resources/Models/scene.obj");

    const ScopedWorkingDirectory cwd(elsewhere.path());
    const auto resolved = resolveResourceRelativePathFrom(installed.path("bin"), "Models/scene.obj");
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(fs::equivalent(*resolved, installed.path("Resources/Models/scene.obj")));
}

TEST(InstallPathsUnit, AnInstalledProgramStartedElsewhereFindsItsResources)
{
    const ScratchTree installed("kat_install_foreign_cwd");
    installed.file("Resources/ShadersSlang/build/spirv/post/post.vs_main.spv");
    installed.dir("bin");
    const ScratchTree elsewhere("kat_install_foreign_cwd_empty");

    const ScopedWorkingDirectory cwd(elsewhere.path());
    const auto resolved =
      resolveResourceRelativePathFrom(installed.path("bin"), "ShadersSlang/build/spirv/post/post.vs_main.spv");
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(fs::equivalent(*resolved, installed.path("Resources/ShadersSlang/build/spirv/post/post.vs_main.spv")));
}

TEST(InstallPathsUnit, ASourceTreeRunFallsBackToTheWorkingDirectory)
{
    const ScratchTree build("kat_install_dev_build");
    build.dir("out");
    const ScratchTree source("kat_install_dev_source");
    source.file("Resources/Models/scene.obj");

    const ScopedWorkingDirectory cwd(source.path());
    const auto resolved = resolveResourceRelativePathFrom(build.path("out"), "Models/scene.obj");
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(fs::equivalent(*resolved, source.path("Resources/Models/scene.obj")));
}

// The IBL bake's key hashes this path: a cwd-relative read could hash another copy than the pipeline was built from.
TEST(InstallPathsUnit, ASpirvPathResolvesToTheFileTheLoaderReads)
{
    const ScratchTree source("kat_install_spirv_probe");
    const std::string relative = "Resources/ShadersSlang/build/spirv/ibl/ibl.kat_resolve_probe.spv";
    source.file(relative);

    const ScopedWorkingDirectory cwd(source.path());
    const fs::path resolved = Kataglyphis::resolveSpirvPath(relative);
    EXPECT_TRUE(resolved.is_absolute()) << resolved;
    std::error_code error;
    EXPECT_TRUE(fs::equivalent(resolved, source.path(relative), error)) << resolved;

    const std::string absolute = source.path(relative).string();
    EXPECT_EQ(Kataglyphis::resolveSpirvPath(absolute), fs::path(absolute));
    const std::string missing = "Resources/ShadersSlang/build/spirv/ibl/ibl.kat_no_such_probe.spv";
    EXPECT_EQ(Kataglyphis::resolveSpirvPath(missing), fs::path(missing));
}

// The narrow name of such a folder does not exist, and asking for it ended the program.
TEST(InstallPathsUnit, ATreeInAFolderTheCodePageCannotHoldIsFound)
{
    const ScratchTree scratch("kat_install_odd_folder");
    const fs::path tree(u8"tree-\U0001F600");
    const std::string shader = "Resources/ShadersSlang/build/spirv/ibl/ibl.kat_resolve_probe.spv";
    scratch.file(tree / "Resources/Models/scene.obj");
    scratch.file(tree / shader);

    const ScopedWorkingDirectory cwd(scratch.path(tree));
    const auto model = resolveResourceRelativePathFrom(std::nullopt, "Models/scene.obj");
    ASSERT_TRUE(model.has_value());
    EXPECT_TRUE(fs::equivalent(*model, scratch.path(tree / "Resources/Models/scene.obj")));
    std::error_code error;
    EXPECT_TRUE(fs::equivalent(Kataglyphis::resolveSpirvPath(shader), scratch.path(tree / shader), error))
      << error.message();
}

TEST(InstallPathsUnit, TheRunningExecutableHasADirectory)
{
#if defined(_WIN32) || defined(__linux__)
    const auto directory = antfrastructure::install_paths::executable_directory();
    ASSERT_TRUE(directory.has_value());
    std::error_code error;
    EXPECT_TRUE(fs::is_directory(*directory, error));
    EXPECT_TRUE(directory->is_absolute());
#else
    GTEST_SKIP() << "no executable lookup on this platform";
#endif
}

TEST(InstallPathsUnit, WindowsKeepsCacheAndLogsUnderLocalAppData)
{
    UserDirectoryEnvironment environment;
    environment.local_app_data = fs::temp_directory_path() / "Local";
    const fs::path base = *environment.local_app_data / "BeschleunigerBallett";
    EXPECT_EQ(perUserDirectory(UserDirectoryKind::Cache, environment, true), base / "cache");
    EXPECT_EQ(perUserDirectory(UserDirectoryKind::Logs, environment, true), base / "logs");
    EXPECT_EQ(perUserDirectory(UserDirectoryKind::Cache, UserDirectoryEnvironment{}, true), std::nullopt);
}

TEST(InstallPathsUnit, LinuxFollowsTheXdgBaseDirectories)
{
    const fs::path absolute = fs::temp_directory_path();
    UserDirectoryEnvironment environment;
    environment.xdg_cache_home = absolute / "cache";
    environment.xdg_state_home = absolute / "state";
    environment.home = absolute / "home";
    EXPECT_EQ(
      perUserDirectory(UserDirectoryKind::Cache, environment, false), absolute / "cache" / "BeschleunigerBallett");
    EXPECT_EQ(
      perUserDirectory(UserDirectoryKind::Logs, environment, false), absolute / "state" / "BeschleunigerBallett");

    // Unset or relative XDG values mean the defaults under HOME.
    environment.xdg_cache_home = fs::path("relative/cache");
    environment.xdg_state_home = std::nullopt;
    EXPECT_EQ(perUserDirectory(UserDirectoryKind::Cache, environment, false),
      absolute / "home" / ".cache" / "BeschleunigerBallett");
    EXPECT_EQ(perUserDirectory(UserDirectoryKind::Logs, environment, false),
      absolute / "home" / ".local" / "state" / "BeschleunigerBallett");

    environment.home = std::nullopt;
    EXPECT_EQ(perUserDirectory(UserDirectoryKind::Cache, environment, false), std::nullopt);
}
