# Conventions and traps

The rules `AGENTS.md` § 4 states in one line, with their detail: how the scripts reach the hub, how the
engine code is written, and what breaks a build or a test run.

## The wrappers

A wrapper here supplies this project's payload; the upstream driver does the work. To know what a wrapper
does, read its driver.

| This repo | Upstream driver (in `third_party/ANTfrastructure/`) |
| --- | --- |
| `scripts/windows/Build-Windows-Container.ps1` | `third_party/ANTfrastructure/windows/scripts/build/Invoke-RepoContainerBuild.ps1` (with `WindowsContainerBuild.Reuse.psm1`) |
| `scripts/linux/cmake-configure-build.sh` / `run-ctest.sh` | `third_party/ANTfrastructure/linux/scripts/lib/cmake-build.sh` / `ctest-run.sh` |
| `scripts/windows/Build-SlangShaders.ps1` / `scripts/linux/compile-slang-shaders.sh` | `third_party/ANTfrastructure/windows/scripts/modules/WindowsSlang.Common.psm1` / `third_party/ANTfrastructure/linux/scripts/lib/slang-compile.sh` |
| `scripts/linux/docs-build-web.sh` | `third_party/ANTfrastructure/linux/scripts/lib/docs-build.sh`, after OxidANT's `third_party/OxidANT/scripts/linux/webgpu-demo-site.sh` |
| `scripts/windows/Compare-PerfBaseline.ps1` | `third_party/ANTfrastructure/windows/scripts/modules/WindowsPerfBaseline.Common.psm1` |
| `scripts/windows/Invoke-ClangCl{Profile,Release}.ps1` / `scripts/linux/run-{debug,profile,release}.sh` | `third_party/ANTfrastructure/windows/scripts/modules/WindowsAppRunner.Common.psm1` / `third_party/ANTfrastructure/linux/scripts/lib/app-runner.sh` |
| `scripts/linux/run-static-analysis-format.sh` / `build-coverage-{gcovr,llvm}.sh` | `third_party/ANTfrastructure/linux/scripts/lib/code-quality.sh` / `coverage.sh` |
| `scripts/linux/run-cargo-tests.sh` / `run-cargo-lints.sh` | `third_party/ANTfrastructure/linux/scripts/02-toolchain/rust/cargo_test.sh` / `cargo_fmt_clippy.sh` |
| `scripts/linux/run-lint-gates.sh`, `renovate-local.sh` | The `linux/scripts/` files of the same names |
| `scripts/windows/Invoke-SyncValidation.ps1` / `Test-AllConfigs.ps1` | `third_party/ANTfrastructure/windows/scripts/modules/WindowsVulkanValidation.Common.psm1` / `WindowsBuildSweep.Common.psm1` |
| `scripts/windows/generated-artifacts.txt` (pathspecs) | `third_party/ANTfrastructure/shared/windows/tests/Repo.GeneratedArtifacts.Tests.ps1` |
| `cmake/ProjectOptions.cmake` | `cmake/*.cmake` |

`Invoke-ClangClDebug.ps1` keeps its own flow: CTest and the fuzz suite run before the launch. It
takes `Resolve-AppExecutablePath` from `WindowsAppRunner.Common`.

## CMake and PowerShell modules

`cmake/` comes before `third_party/ANTfrastructure/cmake/` on `CMAKE_MODULE_PATH`, so a local file of the
same name overrides the hub's
([how](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/cmake/README.md#consuming-them)). The
local modules hold this project's policy, never a reusable mechanism. `ProjectOptions.cmake` sets C++23,
turns exceptions off and makes C++ modules mandatory with a hard `FATAL_ERROR`; it composes the hub's
modules. Beside it sit `CPackOptions.cmake`, `SystemLibDependencies.cmake`, `FetchAssets.cmake` and the
licence modules.

The clang-cl `-fms-compatibility-version` pin lives in the hub
(`MYPROJECT_CLANG_CL_MS_COMPATIBILITY_VERSION`). It names the image's VC Tools, so bump both together.

`scripts/windows/Resolve-BuildModule.ps1` imports the hub's `windows/scripts/modules/` first, then
`scripts/windows/modules/`. That folder holds `Compare-Renderer.Common.psm1` only, and a Pester case
enforces it. `Import-BuildModule` always imports `WindowsScripts.Shared`; a module's own imports stay
private to it.

## The program and its files

- The program is `BeschleunigerBallett`. The MSI's `WIX_UPGRADE_GUID` and the MSIX `Identity Name`
  (`GraphicsEngine`, `Msix.IdentityNameDefault`) keep the old value, so an upgrade works. The `.deb`
  replaces `graphicsengine`. `Src/GraphicsEngineVulkan/` and its logger keep the old spelling.
- An installed program finds its files from its own location (`Src/shared/util/InstallPaths.hpp`), never
  the working directory. Every package lane proves it with `--check_resources`.
- Every build links OxidANT's cxx bridge through Corrosion with `--locked`. Every configuration but Debug
  uses `[profile.bridge]` (`panic = "unwind"`), so `guarded()` turns a loader panic into an error value.

## Windows configurations and sanitizers

`scripts/windows/Build-Windows.ps1` is the one entry point, and the container script runs it.
`Build-Windows.config.psd1` maps its `-Configurations` to presets:

| Configuration | Preset | Build dir | What you get |
| --- | --- | --- | --- |
| `clangcl-debug` | `x64-ClangCL-Windows-Debug` | `build-clangcl-debug` | Debug with ASan and UBSan, the fuzz suite in unit mode |
| `clangcl-profile` | `x64-ClangCL-Windows-Profile` | `build-clangcl-profile` | RelWithDebInfo with tests and benchmarks |
| `clangcl-release` | `x64-ClangCL-Windows-Release` | `build-clangcl-release` | Release with CPack packaging |

- Keep coverage off for the ClangCL presets. With ASan the profile runtime comes from Microsoft's ASan DLL,
  and it crashes the suites at exit after every test passed. Linux measures coverage.
- Under ClangCL, never call `find`, `count` or `remove` on a struct with a defaulted `==`. The image's
  MSVC STL `static_assert`s in its vectorized path
  ([Windows compile failures](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/windows-compile-failures.md#static_assert-failed-unexpected-size-from-stdfind-under-clang-cl)).
  Use `find_if` with a predicate until the image's VC Tools carry microsoft/STL#6298.
  In a test that imports the engine it can refuse `std::span::subspan` too, before its definition; copy the part instead.
- The sanitizer modules are [the hub's](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/cmake/README.md#sanitizers-what-the-modules-actually-do).
  `cmake/ProjectOptions.cmake` applies them for every build type on purpose. Only a preset's
  `myproject_ENABLE_SANITIZER_*` options turn one on or off: `quality-report.toml` refuses a hand-set
  `-fsanitize=` in the build files.
- Only `linux-debug-tsan-clang` and `linux-debug-tsan-GNU` detect data races. There is no Windows
  ThreadSanitizer.
- With ASan on, two places move the clang-cl Debug build to the release CRT: the hub's
  `myproject_apply_compiler_build_flags` and the Rust bridge's `CXXFLAGS`. Keep UBSan beside ASan on
  Windows.

## Builds

- Host `cmake --list-presets` fails with `Unrecognized "version" field`: only the container's CMake reads
  these presets. Pick a preset; never an ad-hoc CMake command line.
- Windows builds run in `ghcr.io/kataglyphis/kataglyphis_beschleuniger:winamd64`, as CI does. The
  container script takes `-Configurations`, not `-Preset`. `-UseBindMount` is slower here than the default
  tar-pipe ([numbers](container-build-caching.md)).
- Pass `-FreshContainer` after deleting a file at the repo root, since the prune removes only stale
  top-level directories. Pass it after any C++23 module-interface change too. `docker rm -f
  bb-build-persistent` resets a wedged build.
- The container script fails the build when the container produced no executables, or one did not reach
  the host. Keep that check.
- On Linux, TSan is selected by preset only: `--use-thread-sanitizer` errors out.
- The Slang precompile is the pre-build hook, and its failure is fatal, so CI never goes green without
  SPIR-V. Use `--allow-prebuild-failure` only on purpose.
- The Linux build scripts refuse a host run. `scripts/linux/run-in-container.sh` runs them and keeps `/build`
  and `/cargo` on named volumes
  ([why](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/linux-containers-on-windows.md#persisting-the-cargo-cache)).
- A GCC build fits a 12 GB container at `--parallel 2`, not more: a GCC unit that imports the renderer
  holds 2.5 GB.
- A test that imports the engine includes `<vulkan/vulkan.hpp>` after the standard headers. GCC 16.2 imports it as a
  header unit, and standard headers after it can fail with "ambiguous overload" or "mangling of … conflicts". A golden
  leaves it to `GoldenRenderHarness.hpp`, and has no `PhysicalDeviceChoices.hpp` when such an error names it.

## Shaders

Vulkan entry points and material modules live under `Resources/ShadersSlang/`. Shared math and WebGPU
sources belong to `third_party/OxidANT/shaders/`: change them in OxidANT and move its pin. Compiled output
is ignored by git, so a fresh clone compiles first ([pipeline](shader-build-pipeline.md),
[sharing](shader-sharing.md)). Keep the cloud-volume module named `noise_volume.slang`: `noise.slang`
would shadow OxidANT's noise module.

## Running on the host

Debug builds need the Vulkan validation layers. Without them the app dies at startup with `-1073740791`
(`0xC0000409`). Install the Vulkan SDK (`winget install VulkanSDK`), or point `VK_LAYER_PATH` at
`VkLayer_khronos_validation.{dll,json}`. The image has them under
`C:\Users\ContainerAdministrator\scoop\apps\vulkan\current\Bin`. Profile and Release need them only with
`KATAGLYPHIS_VULKAN_VALIDATION` set. The run helpers set `ASAN_OPTIONS` with a relative `log_path`
([why](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/agentic-loop-build-matrix.md#windows-asan-note)).
VSync is on by default (Fifo); the golden harness turns it off.

## C++ engine code

- The hub's C++ headers (`third_party/ANTfrastructure/shared/native/`) are included by their bare names. The CMake target
  `kataglyphis_native_headers` brings the folder, and nothing is copied. Change such a header in ANTfrastructure.
- Exceptions are disabled (`-fno-exceptions`, `/EHs-`, `VULKAN_HPP_NO_EXCEPTIONS`). On creation and
  allocation calls, `x = vkCheck(device.createX(info), "msg")` unwraps a `ResultValue`, and
  `vkCheck(result, "msg")` checks a bare result (`Src/GraphicsEngineVulkan/common/Utilities.hpp`). Both log
  and abort. `ASSERT_VULKAN` is retired.
- A path becomes text through the hub's `utf8_path.hpp` or this project's module (`Shared::utf8PathText`), because
  the log, Dear ImGui and OxidANT read UTF-8. Never call `path::string()`: on Windows it is the ANSI code
  page, and a name that page cannot hold ends the program. `quality-report.toml` refuses the call. Open a
  file by the path itself. A model's path is a narrow name (`narrowPath`), since its loaders take one.
- Build graphics pipelines with `kataglyphis.vulkan.pipeline_builder`, naming the pass's attachment
  formats (`setRenderingFormats`, `setViewMask`). Never hand-roll a create-info chain.
- Every pass uses dynamic rendering (`Src/GraphicsEngineVulkan/common/RenderingHelper.hpp`) and sync2
  barriers (`Src/GraphicsEngineVulkan/common/ImageBarrierHelper.hpp`), and owns the layout transitions
  around it. There is no `VkRenderPass` or `VkFramebuffer`. Device selection rejects a device without
  `dynamicRendering` and `synchronization2`.
- The scene targets are one set for every frame in flight, so a pass's first barrier on one waits out the
  previous frame's use. A scene pass takes `VulkanRenderer::sceneExtent()`, never the swapchain's
  ([post-processing](post-processing.md#the-scene-targets)).
- Memory goes through VMA. `VulkanBuffer` and `VulkanImage` are move-only and release in the destructor;
  `cleanUp()` is idempotent, for early teardown. Only a graceful shutdown writes the pipeline cache file.
- Save a cache file with `writeCacheFile` (`Src/shared/util/CacheFile.hpp`): it renames a temporary file
  over the old one, so a crash leaves that whole. `readCacheFile` takes the size above which a file is not
  read.
- Slang emits `"main"` as the SPIR-V entry point, so every `pName` is `"main"`.
- Clip-space y points down in Vulkan and up in WebGPU. A fullscreen pass inverts its uv with
  `fullscreen_uv_to_ndc` (`third_party/OxidANT/shaders/common/fullscreen.slang`), never by hand.
- The editor docks beside the scene, and `projection` centres the camera in the free rect. Screen-space
  code must derive from `projection` and `inv_projection`. The golden harness hides the editor
  (`setOverlayVisible(false)`).

## PowerShell scripts

- Every `.ps1` and `.psm1` outside `third_party/` declares `#requires -Version 7.0`.
- Scripts are PascalCase `Verb-Noun` with a `Get-Verb` verb. Spell the case exactly when you name one: git
  pathspecs, ripgrep globs and the Linux lane are case-sensitive.
- Pester suites are `<Subject>.Tests.ps1`. Modules are `<Area>.Common.psm1` with an explicit
  `Export-ModuleMember`. Bash stays kebab-case.
- The ARM64 source-copy Pester suite uses the hub's parsed loop and fixture helpers; Ballett's shader list,
  mutation and path assertions stay in this repo.
- `scripts/windows/tests/` holds this project's suites only; an upstream module's suite goes upstream. After
  an upstream change, run the hub's `third_party/ANTfrastructure/windows/scripts/tests/Invoke-Tests.ps1`.

## Tests

- A container-generated tree is unreadable to host `ctest`: run `.\build-clangcl-debug\commitTestSuite.exe`
  directly.
- `GoldenRender.*` and `Integration.*` skip in the Windows container and without an adapter; in CI a skip
  fails the run ([GPU golden testing](gpu-golden-testing.md)).
- `Invoke-SyncValidation.ps1` fails on `SYNC-HAZARD` or `VUID-`. Add `-GpuAssisted` after touching a
  shader's buffer-device-address reads.
- Every benchmark must run in CI, which never gates timings. `Compare-PerfBaseline.ps1` and
  `Test-GpuTimingBudget.ps1` are local tools ([GPU pass budgets](gpu-golden-testing.md#gpu-pass-budgets)).
- Keep the three thresholds, the messages and the failure exit code of `Compare-RendererPixels.ps1`. Its
  exit 2 is never a pass.
- Prefer assertions that survive driver and machine differences, such as structural pixel properties and
  invariants, over exact values.
- `BuildIntegrity` reads raw source, comments included. It matches `[shader(`, `BENCHMARK(` and
  `kataglyphis_add_fuzz_suite(` by substring and looks around `return;`, `.value` and filesystem calls.
  Search `buildIntegrity*Suite.cpp` and `BuildIntegrityScan.*` for a file's name before you reword a
  comment in it.

## The fuzz suite

- Every `Test/fuzz/*.cpp` goes into one `fuzzTestSuite`. The hub's `KataglyphisFuzzTest.cmake` builds it,
  registers it with ctest and gives Abseil and FuzzTest the tree's ASan, whose `raw_hash_set` layout must match.
- Never link `VulkanEngineCore`: the renderer's static initializers crash a bare FuzzTest main.
- `linux-fuzz-clang` is coverage-guided fuzzing (`KATAGLYPHIS_FUZZING_MODE`), which `fuzz.yml` runs twice a week
  and before a release; every other clang Debug tree runs the seeds in unit mode.

## Dependency upgrades

The Renovate GitHub App opens PRs; merge them after review. From WSL, `bash ./scripts/linux/renovate-local.sh`
lists what is behind, and `--apply --dry-run` shows the plan. `--apply` moves every direct submodule,
FUZZTEST included, to its remote default branch tip and rewrites the other pins it reports. It stages
nothing, and CI never applies upgrades
([how](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/dependency-updates.md)).
