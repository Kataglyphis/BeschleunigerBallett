# AGENTS.md

Guidance for AI agents and new contributors working in BeschleunigerBallett (a Vulkan graphics-engine playground
with a Rust WebGPU sibling renderer: C++23/C17, CMake presets, Rust through Corrosion).

**Reuse before adding Bash or PowerShell code.** Search this repository and every direct submodule, including
`third_party/ANTfrastructure`, for an existing implementation. Call or extend its canonical owner, passing
project-specific values as arguments. For new behavior needed by multiple consumers, create or extend one shared
owner module and call it here. Keep unique product logic in this repository.

## Start here: routing

| If you are doing this | Start with |
| --- | --- |
| Building anything on Windows | `Build-Windows-Container.ps1` ([Fast path](#fast-path-windows-build-run-verify)). Never invoke CMake/Ninja/MSBuild on the host. |
| Running the engine / seeing pixels | `scripts/windows/Invoke-ClangCl*.ps1` from the **repo root** ([Running on the Host](#running-on-the-host-windows)) |
| Changing a shader | Vulkan sources under `Resources/ShadersSlang/`, shared/WebGPU ones in OxidANT's `shaders/`; run `Build-SlangShaders.ps1` and the affected renderer regression ([`shader-build-pipeline.md`](docs/source/shader-build-pipeline.md)) |
| Adding or changing a test | `Test/commit/VulkanEngine/` (CPU + GPU golden), `Test/fuzz/`, `Test/perf/`; always in scope ([Testing](#testing)) |
| Touching render passes, barriers, frames-in-flight | Golden suites on the host GPU **and** `Invoke-SyncValidation.ps1` ([`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md)) |
| Refactoring the renderer / device path | The per-unit verification loop in [`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md); log the change in [`cpp-renderer-improvements.md`](docs/source/cpp-renderer-improvements.md) |
| "My build produced nothing" / "my deleted file still builds" | `-FreshContainer`, and the delivery check that fails the build ([Container builds](#containerized-windows-builds-stevedore)) |
| Writing a script, module, or general-purpose doc | Probably upstream ([the reuse rule](#rule-reusable-work-belongs-in-antfrastructure), [What ANTfrastructure owns](#what-antfrastructure-owns--links-only)) |
| Bumping a submodule pin, or any dependency | `bash ./scripts/linux/renovate-local.sh` from WSL ([Dependency upgrades](#dependency-upgrades-renovate-as-a-local-cli)); never a bare `git submodule update --remote` |
| Pushing and expecting CI to tell you something; releasing | [What CI runs](#what-ci-runs-and-what-it-does-not), then [`ci.md`](docs/source/ci.md). A push to `main` releases `VERSION.txt`'s version once every lane is green: raise it and give it a `CHANGELOG.md` section first |
| Changing the Rust WebGPU renderer | `third_party/OxidANT/crates/webgpu_renderer`, which owns its docs (decision D6): [`webgpu-renderer-roadmap.md`](third_party/OxidANT/crates/webgpu_renderer/docs/webgpu-renderer-roadmap.md) |
| Touching the clouds subsystem | [`clouds.md`](docs/source/clouds.md) |
| Packaging, scenes, the docs build | [`getting_started.md`](docs/source/getting_started.md) (§ Scenes, § Packaging), [`documentation_workflow.md`](docs/source/documentation_workflow.md) |

### Repo map

| Path | What lives there |
| --- | --- |
| `Src/GraphicsEngineVulkan/` | The C++ Vulkan engine (`app`, `renderer`, `vulkan_base`, `memory`, `scene`, `gui`, `window`, `common`) |
| `Src/shared/`, `Src/KomputePlayground/` | Renderer-agnostic frontend/scene/imgui/util code; the Kompute compute playground |
| `Test/commit/VulkanEngine/` | The main gtest suite (`commitTestSuite.exe`): CPU suites plus `GoldenRender.*` / `Integration.*`; `goldenRender*Suite.cpp` and `buildIntegrity*Suite.cpp` hold one subject each, over `GoldenRenderHarness` and `BuildIntegrityScan` |
| `Test/compile/`, `Test/fuzz/`, `Test/perf/` | Compile-time checks, FuzzTest targets, Google Benchmark suite (`perfTestSuite`) |
| `Resources/ShadersSlang/` | Vulkan/test Slang + `shader-manifest.json`, which imports OxidANT's manifest; compiled output under `build/` is gitignored |
| `third_party/OxidANT/` | The Rust side (`crates/`, incl. `webgpu_renderer` and `gui`) and the canonical shared/WebGPU Slang (`shaders/`) |
| `third_party/ANTfrastructure/`; `scripts/` | The submodule that owns every reusable script, module and doc; this repo's thin wrappers over its drivers, plus the payload |
| `cmake/` | This project's build **policy** only ([CMake modules](#cmake-modules-local-first-then-antfrastructure)) |

### Large tracked assets

The scenes and the skybox are not tracked: they are [AssetANT](https://github.com/Kataglyphis/AssetANT) release
archives pinned by SHA-256 in `Resources/assets.lock` and `Resources/skyboxes.lock`. Every configure and
`cmake -P cmake/FetchAssets.cmake` extracts them, which needs Python 3.12+ on `PATH`. A changed scene is a new
AssetANT release and a new lock line: never commit a scene, and LFS is out
([`getting_started.md` § Scenes](docs/source/getting_started.md#scenes): what stays tracked, stamps, adding a fixture).

## What ANTfrastructure owns — links only

These topics live in `third_party/ANTfrastructure`. **This file does not restate them**: one sentence of
orientation and a link ([`INDEX.md` § If you are about to write a procedure in a consumer repo](third_party/ANTfrastructure/docs/INDEX.md#if-you-are-about-to-write-a-procedure-in-a-consumer-repo)).

| Topic | Upstream document |
| --- | --- |
| Which repo a piece of knowledge belongs in; the family's topic → owner index | [`INDEX.md` § Where does a piece of knowledge belong?](third_party/ANTfrastructure/docs/INDEX.md#where-does-a-piece-of-knowledge-belong), [`INDEX.md`](third_party/ANTfrastructure/docs/INDEX.md) |
| Code comments: one line, only the why; searching with `rg`, not `grep -r` | [Comments](third_party/ANTfrastructure/AGENTS.md#comments-one-line-only-the-why), [Searching](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/AGENTS.md#searching-the-tree-ripgrep-rg) |
| Wiring a project to the loop, the container flows, launchers and CI actions; the one file a consumer owns (`Resolve-BuildModule.ps1`); calling conventions | [`adopting-in-a-new-project.md`](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md), [§ 1](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#1-the-one-file-that-cannot-live-here), [§ 8](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#8-calling-conventions-what-every-consumer-looks-like) |
| Agentic loop: architecture, engines, config, prompts, module API; the build matrix and sanitizer env vars | [adopting § 4](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#4-the-agentic-loop), [`windows-agentic-loop.md`](third_party/ANTfrastructure/docs/windows-agentic-loop.md), [`agentic-loop-build-matrix.md`](third_party/ANTfrastructure/docs/agentic-loop-build-matrix.md) |
| The Windows container image; building inside it (transports, the reusable container, sccache and C++23 modules, the path limit, `docker exec`, the wcifs lock) | [`windows-builds.md`](third_party/ANTfrastructure/docs/windows-builds.md), [`windows-container-build-performance.md`](third_party/ANTfrastructure/docs/windows-container-build-performance.md) |
| sccache shared with the other build hosts; the bucket's server | [`windows-build-resources.md` § Two cache levels](third_party/ANTfrastructure/docs/windows-build-resources.md#two-cache-levels), [`linux/sccache-s3/README.md`](third_party/ANTfrastructure/linux/sccache-s3/README.md) |
| Windows arm64 cross builds and the `container-ci-windows.yml` caller contract | [`windows-cross-builds.md`](third_party/ANTfrastructure/docs/windows-cross-builds.md) |
| Running the Linux image locally; sizing the WSL VM; a Windows-on-Arm build host | [`rancher-desktop-linux-containers.md`](third_party/ANTfrastructure/docs/rancher-desktop-linux-containers.md), [§ Sizing the VM](third_party/ANTfrastructure/docs/rancher-desktop-linux-containers.md#sizing-the-vm-for-container-builds), [`windows-on-arm-dev-host.md`](third_party/ANTfrastructure/docs/windows-on-arm-dev-host.md) |
| Which CI lanes run when, the release; reading CI status with `gh` | [`branch-and-release-strategy.md`](third_party/ANTfrastructure/docs/branch-and-release-strategy.md), [`ci-build-triggers.md`](third_party/ANTfrastructure/docs/ci-build-triggers.md), [`github-cli-pipeline-monitoring.md`](third_party/ANTfrastructure/docs/github-cli-pipeline-monitoring.md) |
| Dependency upgrades; moving checkouts to their branch tips; adopting a rewritten history | [`dependency-updates.md`](third_party/ANTfrastructure/docs/dependency-updates.md), [adopting § Submodule maintenance](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#submodule-maintenance) |
| clang-format / clang-tidy / cmake-format rules and the lint gates' contracts; the shared CMake modules | [`code-quality-tooling.md`](third_party/ANTfrastructure/docs/code-quality-tooling.md), [`cmake/README.md`](third_party/ANTfrastructure/cmake/README.md) |

## Fast path: Windows build, run, verify

**On Windows, always build in Stevedore (Docker) through the container build script**: the host toolchain is not
what CI builds with, and host `cmake` cannot read this repo's presets.

1. **Build** (the default is all three clang-cl configurations; `-RunTests` adds the CPU suites in the container):
   `pwsh -ExecutionPolicy Bypass -File .\scripts\windows\Build-Windows-Container.ps1 -Configurations "clangcl-debug"`
2. **The artifacts** stream back from the reusable container `bb-build-persistent` into `build-clangcl-<config>\`:
   the exe, `commitTestSuite.exe`, the fuzz executables, `compile_commands.json`, `logs\`, the ASAN DLL in `bin\`.
3. **Run on the host** from the **repo root** (no swapchain in a container; `Resources/` loads cwd-relative):
   `scripts\windows\Invoke-ClangClDebug.ps1` (ctest + fuzz exes + launch), `Invoke-ClangClProfile.ps1`, `Invoke-ClangClRelease.ps1`.
4. **Changed rendering or the device path?** The GPU suites *skip* in the container, so a green build proves
   nothing: run them on the host ([`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md)).

## Build System Overview

`CMakePresets.json` drives everything: pick a preset, never an ad-hoc CMake command line. **Trap:** host
`cmake --list-presets` fails with `Unrecognized "version" field`: the host's CMake 3.29 cannot read `"version": 10`
presets, only the container's can. It is not a broken checkout.

- **The program is `BeschleunigerBallett`.** The MSI's `WIX_UPGRADE_GUID` and the MSIX `Identity Name`
  (`GraphicsEngine`, `Msix.IdentityNameDefault`) keep the old value so an upgrade works; the .deb replaces `graphicsengine`. Keep the old
  spelling in `Src/GraphicsEngineVulkan/` and its logger.
- **An installed program finds its files from its own location** (`Src/shared/util/InstallPaths.hpp`), never the
  working directory; every package lane proves it with `--check_resources`.
- **The version is `VERSION.txt`.** Bump it with `bash ./scripts/linux/bump-version.sh <x.y.z>` and nothing else.
- **Every build links OxidANT's cxx bridge through Corrosion, `--locked`.** Every configuration but Debug uses
  `[profile.bridge]` (`panic = "unwind"`), so `guarded()` turns a loader panic into an error value, not an abort.

### Windows configurations (Build-Windows.ps1)

`scripts/windows/Build-Windows.ps1` is the single entry point (the container script runs it). `-Configurations` map
to presets in `Build-Windows.config.psd1`, which the hub's `Get-BuildWorkspaceConfig` selects:

| Configuration | Preset | Build dir | What you get |
| --- | --- | --- | --- |
| `clangcl-debug` | `x64-ClangCL-Windows-Debug` | `build-clangcl-debug` | Debug + **ASAN** + UBSan, FuzzTest fuzzing mode |
| `clangcl-profile` | `x64-ClangCL-Windows-Profile` | `build-clangcl-profile` | RelWithDebInfo + tests/benchmarks |
| `clangcl-release` | `x64-ClangCL-Windows-Release` | `build-clangcl-release` | Release + CPack packaging |
| `msvc-debug`, `msvc-release` | `x64-MSVC-Windows-{Debug,Release}` | `build-msvc-{debug,release}` | MSVC (cl) builds, optional steps |

- **Coverage stays OFF for the ClangCL presets**: with ASan the profile runtime comes from Microsoft's ASan DLL
  and crashes the suites at exit after every test passed. Linux measures coverage.
- **No `find`/`count`/`remove` on a defaulted-`==` struct under ClangCL**: the image's MSVC STL `static_assert`s
  in its vectorized path ([`failure-modes.md`](third_party/ANTfrastructure/docs/failure-modes.md#static_assert-failed-unexpected-size-from-stdfind-under-clang-cl)).
  Use `find_if` with a predicate until the image's VC Tools carry microsoft/STL#6298.

### Sanitizer semantics

The modules' behaviour is [the hub's](third_party/ANTfrastructure/cmake/README.md#sanitizers-what-the-modules-actually-do).
`cmake/ProjectOptions.cmake` applies them for every build type on purpose; the MSVC Debug preset turns ASAN off.

- <a id="there-is-no-windows-threadsanitizer"></a>**Only `linux-debug-tsan-clang` and `linux-debug-tsan-GNU` detect
  data races.** There is no Windows ThreadSanitizer.
- **With ASAN on, three places move the clang-cl Debug build to the release CRT**: the hub's `/MDd` strip, the
  `CMAKE_MSVC_RUNTIME_LIBRARY` override and the Rust bridge's `CXXFLAGS`. Keep UBSan beside ASAN on Windows.

## Containerized Windows Builds (Stevedore)

Builds run in `ghcr.io/kataglyphis/kataglyphis_beschleuniger:winamd64`, as CI does. The mechanism is
[the hub's](third_party/ANTfrastructure/docs/windows-container-build-performance.md#transports-how-to-set-up-both);
this repo's numbers: [`container-build-caching.md`](docs/source/container-build-caching.md). The default transport
is a tar-pipe; `-UseBindMount` measured slower here. The script takes `-Configurations`, **not** `-Preset`.

- **`-FreshContainer` after a file deleted at the repo root** (the prune removes stale top-level directories only)
  **and after ANY C++23 module-interface change**. `docker rm -f bb-build-persistent` resets a wedged build.
- The script **fails the build** when the container produced no executables or one did not reach the host. Do
  not "fix" that check.

## Linux Builds

- `scripts/linux/cmake-configure-build.sh --preset linux-debug-clang --build-dir build` configures and builds
  ([`getting_started.md`](docs/source/getting_started.md#linux-workflow)). TSan is selected by preset only:
  `--use-thread-sanitizer` errors out rather than silently doing nothing.
- The Slang precompile is the pre-build hook, and its failure is **fatal**: a silent `|| warn` once left CI green
  with no SPIR-V. Use `--allow-prebuild-failure` only deliberately.
- Locally, pass `--build-dir /tmp/...` (a build dir on the bind-mounted tree breaks FetchContent and cargo) and a
  named volume as `--cargo-cache-dir` ([the recipe](third_party/ANTfrastructure/docs/rancher-desktop-linux-containers.md#persisting-the-cargo-cache)).
- A GCC build fits a 12 GB container at `--parallel 2`, not more: a GCC unit importing the renderer holds 5-6 GB.

## Shaders: Slang (unified SPIR-V + WGSL)

Vulkan entry points and material modules live under `Resources/ShadersSlang/`; shared math and WebGPU sources
belong to `third_party/OxidANT/shaders/`, so make those changes in OxidANT and move its pin. Compiled output is
gitignored: a fresh clone must compile before the engine has anything to load
([`shader-build-pipeline.md`](docs/source/shader-build-pipeline.md), [`shader-sharing.md`](docs/source/shader-sharing.md)).
Keep the cloud-volume module named `noise_volume.slang`: `noise.slang` would shadow OxidANT's noise module.

## Rule: Reusable Work Belongs in ANTfrastructure

**Before writing a script, module, or doc here, ask whether another project could use it. If yes, it goes into
`third_party/ANTfrastructure` and this repo consumes it — never a copy**
([the split](third_party/ANTfrastructure/docs/INDEX.md#where-does-a-piece-of-knowledge-belong)). PowerShell goes to
`windows/scripts/modules/`, Bash to `linux/scripts/lib/` or `01-core/`, docs to `docs/`. What stays here: engine
code, shaders, presets, the *payload* the shared drivers execute, and `Resolve-BuildModule.ps1`, which finds the hub.
<a id="shipping-a-change-that-spans-both-repos"></a>**A change spanning both repos** ships together, ANTfrastructure
pushed **first** (CI resolves its actions at `@develop`), with the submodule pin bumped in the same change.

### The wrapper map

**To know what a wrapper does, read the upstream driver**; the wrapper only supplies the payload.

| This repo | Upstream driver (in `third_party/ANTfrastructure/`) |
| --- | --- |
| `scripts/windows/Build-Windows-Container.ps1` | `windows/scripts/build/Invoke-RepoContainerBuild.ps1` (→ `WindowsContainerBuild.Reuse.psm1`'s `Invoke-ContainerBuild`, `WindowsContainerImage.Common.psm1`'s `Get-CiImageReference`) |
| `scripts/linux/cmake-configure-build.sh` / `run-ctest.sh` | `linux/scripts/lib/cmake-build.sh` / `ctest-run.sh` |
| `scripts/windows/Build-SlangShaders.ps1` / `scripts/linux/compile-slang-shaders.sh` | `windows/scripts/modules/WindowsSlang.Common.psm1` / `linux/scripts/lib/slang-compile.sh` |
| `scripts/linux/docs-build-web.sh` | `linux/scripts/lib/docs-build.sh` (the WebGPU demo rebuild in front of it is this repo's) |
| `scripts/windows/Compare-PerfBaseline.ps1` | `windows/scripts/modules/WindowsPerfBaseline.Common.psm1` |
| `scripts/windows/Invoke-ClangCl{Profile,Release}.ps1` / `scripts/linux/run-{debug,profile,release}.sh` | `windows/scripts/modules/WindowsAppRunner.Common.psm1` (`Invoke-AppRun`, `Resolve-AppExecutablePath`) / `linux/scripts/lib/app-runner.sh` |
| `scripts/linux/run-static-analysis-format.sh` / `build-coverage-{gcovr,llvm}.sh` | `linux/scripts/lib/code-quality.sh` / `coverage.sh` |
| `scripts/linux/wasm-size-budget.sh` / `scripts/windows/Test-WasmSizeBudget.ps1` | `linux/scripts/lib/wasm-opt.sh` / `windows/scripts/modules/WindowsWasmOpt.Common.psm1` |
| `scripts/linux/run-cargo-tests.sh` / `run-cargo-lints.sh` | `linux/scripts/02-toolchain/rust/cargo_test.sh` / `cargo_fmt_clippy.sh` |
| `scripts/linux/run-lint-gates.sh`, `renovate-local.sh`, `ci-image-ref.sh` | the `linux/scripts/` files of the same names |
| `scripts/windows/Invoke-SyncValidation.ps1` / `Test-AllConfigs.ps1` | `windows/scripts/modules/WindowsVulkanValidation.Common.psm1` / `WindowsBuildSweep.Common.psm1` |
| `scripts/agentic-loop/Invoke-AgenticLoop.ps1` / `Run-AgenticLoop.sh` | `windows/scripts/modules/WindowsAgenticLoop.Common.psm1` / `linux/scripts/lib/agentic-loop.sh` |
| `scripts/windows/generated-artifacts.txt` | `shared/windows/tests/Repo.GeneratedArtifacts.Tests.ps1`, which reads its pathspecs |
| `cmake/ProjectOptions.cmake` | `cmake/*.cmake` |

`Invoke-ClangClDebug.ps1` keeps its own flow (CTest and the fuzz executables before launching) but takes
`Resolve-AppExecutablePath` from `WindowsAppRunner.Common`.

### CMake modules (local first, then ANTfrastructure)

`cmake/` comes before `third_party/ANTfrastructure/cmake/` on `CMAKE_MODULE_PATH`, so a same-named local file
overrides an upstream one ([consuming them](third_party/ANTfrastructure/cmake/README.md#consuming-them)). The local
modules hold **this project's policy**, never a reusable mechanism: `ProjectOptions.cmake` (C++23, exceptions
always off, C++ modules mandatory as a hard `FATAL_ERROR`; it composes the upstream modules), `CPackOptions.cmake`,
`SystemLibDependencies.cmake`, `FetchAssets.cmake` and the licence modules. The clang-cl
`-fms-compatibility-version` pin is upstream (`MYPROJECT_CLANG_CL_MS_COMPATIBILITY_VERSION`) and names the image's
VC Tools: bump them together.

### PowerShell module resolution

`scripts/windows/Resolve-BuildModule.ps1` imports the hub's `windows/scripts/modules/` first, then
`scripts/windows/modules/`, which holds `Compare-Renderer.Common.psm1` only (a Pester case enforces it). It and `scripts/linux/lib/antfrastructure.sh`
copy the hub's templates: re-copy them after an upstream change, never edit them here
([the template trees](third_party/ANTfrastructure/shared/config/README.md#the-template-trees-are-owners-too)).
`Import-BuildModule` imports `WindowsScripts.Shared` unconditionally: a module's own imports stay private to it.

## Critical Invariant: Submodule Pins

Builds are only supported against the **recorded submodule gitlinks**; `git submodule update --checkout --recursive`
restores them. If a drifted submodule is what you want, update the gitlink AND fix the fallout in the same change.
For local work on the newest code, use the hub's `git-sync-branches.sh`
([adopting](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#putting-every-checkout-on-its-branch)).

- **Abseil coupling:** `ABSL_TAG` in `third_party/CMakeLists.txt` is declared first and wins, so it must stay >=
  FuzzTest's `absl_TAG` or configure fails with missing `absl::*` targets. Both are at `20260817.0`: the next
  FuzzTest Abseil bump must move `ABSL_TAG` in the same change. No gate checks it.
- **The drift guard** is the hub's `Submodule.Pins.Tests.ps1`, run by the always-on `submodule-pins.yml`: each pin
  checked out, at its gitlink, reachable from its remote. Do not re-add a local fork. By hand:
  `$env:ANTFRASTRUCTURE_PIN_CHECK_REPO_ROOT = $PWD; Invoke-Pester third_party/ANTfrastructure/shared/windows/tests/Submodule.Pins.Tests.ps1`.

### Dependency upgrades: Renovate as a local CLI

`bash ./scripts/linux/renovate-local.sh` lists what is behind, `--apply --dry-run` shows the plan. Run it from WSL
(no node on the Windows host). `--apply` moves every direct submodule, FUZZTEST included, to its remote default
branch tip and rewrites the other pins it reports; it refuses a manager it cannot locate exactly and stages nothing.
Only this CLI reads `.github/renovate.json`: no Renovate GitHub App, and CI never applies upgrades
([`dependency-updates.md`](third_party/ANTfrastructure/docs/dependency-updates.md)).

## Running on the Host (Windows)

**Debug builds require the Vulkan validation layers**; without them the app dies at startup with `-1073740791`
(`0xC0000409`). Install the Vulkan SDK (`winget install VulkanSDK`) or point `VK_LAYER_PATH` at
`VkLayer_khronos_validation.{dll,json}` (in the image under `C:\Users\ContainerAdministrator\scoop\apps\vulkan\current\Bin`).
Profile/Release need them only with `KATAGLYPHIS_VULKAN_VALIDATION` set. The run helpers set `ASAN_OPTIONS` with a
relative `log_path` ([why](third_party/ANTfrastructure/docs/agentic-loop-build-matrix.md#windows-asan-note)). VSync is
on by default (Fifo); the golden harness pins it off.

## Testing

- **C++ tests:** `ctest --test-dir <build-dir> --output-on-failure`. Host `ctest` cannot read a container-generated
  tree: run `.\build-clangcl-debug\commitTestSuite.exe` directly.
- **GPU tests** (`GoldenRender.*`, `Integration.*`) skip in the Windows container and run on the host GPU; in CI a
  skip fails the run. Setup, the cwd rule, writing goldens: [`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md).
- **Synchronization validation** catches missing barriers no pixel oracle sees. Run
  `pwsh -ExecutionPolicy Bypass -File .\scripts\windows\Invoke-SyncValidation.ps1` after touching render passes,
  barriers, or frames-in-flight; it fails on `SYNC-HAZARD` or `VUID-`. Add `-GpuAssisted` after touching a shader's
  buffer-device-address reads: it catches out-of-buffer reads.
- **Benchmarks** must all run in CI, which never gates timings. `Compare-PerfBaseline.ps1` and
  `Test-GpuTimingBudget.ps1` are local tools ([GPU pass budgets](docs/source/gpu-golden-testing.md#gpu-pass-budgets)).
  Preserve `Compare-RendererPixels.ps1`'s three thresholds, messages and failure exit code; its exit 2 is never a pass.
- **Pester** (`scripts/windows/tests/`) holds project-specific suites only; an upstream module's suite goes upstream.
  After an upstream change, run the hub's `windows/scripts/tests/Invoke-Tests.ps1`. Periodically run more than the
  debug loop: `clangcl-profile` (where benchmarks mean something), sync validation, `Test-AllConfigs.ps1`.

**Adding tests is always in scope.** A behaviour fix should arrive with a test that would have caught it. Prefer
assertions that survive driver and machine differences (structural pixel properties, invariants, ordering) over
exact values; GPU tests skip themselves when no adapter is present.

**A warning in our code is an error**, and `scripts/linux/warning-census.txt` fails a new warning and a fixed one
whose row stays. Fix the warning rather than silence it
([`code-quality.md`](docs/source/code-quality.md#warnings-errors-in-every-own-target-a-census-behind-them)).
**clang-format is a failing gate**, graded by the hub's pinned LLVM, never a distro build; run
`git config blame.ignoreRevsFile .git-blame-ignore-revs` once per clone.

**`BuildIntegrity` reads raw source, comments included.** It matches `[shader(`, `BENCHMARK(` and
`kataglyphis_add_fuzz_test(` by substring and looks around `return;`, `.value` and filesystem calls. Grep
`buildIntegrity*Suite.cpp` and `BuildIntegrityScan.*` for a file's name before rewording a comment in it.

**Fuzz targets** (`Test/fuzz/`):
- On Linux the whole project builds with ASan (`linux-debug-asan-clang`): Abseil's `raw_hash_set` layout follows
  ASan, so ASan on the targets alone is an ODR violation that crashes at startup.
- Never link `VulkanEngineCore`: the renderer's static initializers crash a bare fuzztest main.
- Keep them out of ctest discovery, which executes the binaries (they crash without project-wide ASan). The two
  abseil random headers come before `fuzztest.h`; a force-include breaks the module compile.

## What CI runs, and what it does not

A push or PR runs Linux x64 (not on a docs-only commit) and the gates. The other four platform lanes run when a
commit message asks (`[ci windows]`, `[ci arm64]`, `[ci riscv64]`) or by hand. Every push to `main` is a release.
No lane has a hardware GPU: the GPU suites run on llvmpipe and lavapipe. The job bodies come from the hub's
`develop` branch without a pin, so a hub push changes this repo's CI on the next run. Every lane, its trigger and
how to read a red run, including <a id="the-riscv64-lane"></a>the riscv64 lane's GPU shards:
[`docs/source/ci.md`](docs/source/ci.md).

## Code Conventions (C++ engine)

- **Exceptions are disabled project-wide** (`-fno-exceptions`, `/EHs-`, `VULKAN_HPP_NO_EXCEPTIONS`). On creation
  and allocation calls, `x = vkCheck(device.createX(info), "msg")` (`common/Utilities.hpp`) unwraps a
  `ResultValue` and `vkCheck(result, "msg")` checks a bare result; both log and abort. `ASSERT_VULKAN` is retired.
- Build graphics pipelines with `kataglyphis.vulkan.pipeline_builder`, naming the pass's attachment formats
  (`setRenderingFormats`, `setViewMask`), never a hand-rolled create-info chain.
- Every pass uses dynamic rendering (`common/RenderingHelper.hpp`) and sync2 barriers
  (`common/ImageBarrierHelper.hpp`) and owns the layout transitions around it; there is no `VkRenderPass` or
  `VkFramebuffer`. A device without `dynamicRendering` and `synchronization2` is rejected at selection.
- The scene targets are one set for every frame in flight, so a pass's first barrier on one waits out the previous
  frame's use. A scene pass takes `VulkanRenderer::sceneExtent()`, never the swapchain's extent
  ([`post-processing.md`](docs/source/post-processing.md#the-scene-targets)).
- Memory goes through VMA; `VulkanBuffer`/`VulkanImage` are move-only and release in the destructor (`cleanUp()`
  is idempotent, for early teardown). `pipeline_cache/kataglyphis_pipeline.cache` is written on graceful shutdown only.
- Slang emits `"main"` as the SPIR-V entry point, so every `pName` is `"main"`. Clip-space y is down in Vulkan and
  up in WebGPU: a fullscreen pass inverts its uv with `fullscreen_uv_to_ndc` (`common/fullscreen.slang`), never by hand.
- The editor docks beside the scene and `projection` centres the camera in the free rect: screen-space code must
  derive from `projection`/`inv_projection`. The golden harness hides the editor (`setOverlayVisible(false)`).
- Model loading: [`model-loading.md`](docs/source/model-loading.md). The verification loop and the change log are
  [`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md)'s and
  [`cpp-renderer-improvements.md`](docs/source/cpp-renderer-improvements.md)'s; do not restate them here.

## Code Conventions (PowerShell scripts)

- **Every `.ps1` and `.psm1` outside `third_party/` declares `#requires -Version 7.0`**
  ([upstream's conventions](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#8-calling-conventions-what-every-consumer-looks-like)).
- **Scripts are PascalCase `Verb-Noun`** with a `Get-Verb`-approved verb. Spell the case exactly when referencing
  one: git pathspecs, ripgrep globs and the Linux lane are case-sensitive.
- Pester suites are `<Subject>.Tests.ps1`, modules `<Area>.Common.psm1` with an explicit `Export-ModuleMember`.
  Bash stays kebab-case (except `Run-AgenticLoop.sh`, beside its PowerShell twin).

## Agentic Loop

A planner writes task entries to `BACKLOG.md`; an executor drains them one at a time. The queue must be drained
before the planner adds tasks; `- [b]` tasks are blocked and do not count. The loop and its prompts are
[upstream's](third_party/ANTfrastructure/docs/windows-agentic-loop.md); this repo owns `scripts/agentic-loop/prompts/`.
**`.opencode/agents/` is generated: edit the overlay, never the generated file** ([README](scripts/agentic-loop/README.md)).

## Docs

**Docs are short and precise**, written by [the hub's rules](third_party/ANTfrastructure/docs/writing-docs.md).
Each topic has exactly one home here or in the hub; link, do not copy.

| Where | Owns |
| --- | --- |
| `README.md` | The front page: what the project is, highlights, the quick start, one row per guide ([the README rule](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/repository-family.md#the-readme-rule)) |
| `BACKLOG.md` | **All** open work: sized commitments, then ideas and recurring chores |
| `AGENTS.md` (this file) | How to build/test/run here, invariants, code conventions |
| `docs/source/ci.md` | What each CI lane runs and when, the release, the docs site, the lint gates |
| `docs/source/getting_started.md`, `documentation_workflow.md` | Prerequisites, presets, scenes and tracked assets, running the engine, packaging; building the docs site and the WebGPU demo |
| `docs/source/gpu-golden-testing.md`, `cpp-renderer-improvements.md` | GPU golden suites, the llvmpipe and lavapipe runs, the host verification loop, sync validation; the C++ engine's chronological change log |
| `docs/source/model-loading.md`, `path-tracing.md`, `clouds.md`, `post-processing.md` | Engine guides, one subsystem each |
| `docs/source/shader-sharing.md`, `shader-build-pipeline.md` | One Slang source for both renderers; the Slang→SPIR-V/WGSL build step |
| `docs/source/code-quality.md`, `container-build-caching.md`, `webgpu-srgb-audit.md`, `LICENSES-README.md` | Format/tidy commands and the warning census; container build numbers; colour-space decisions; third-party licences |
| `docs/source/webgpu-renderer-roadmap.md`, `webgpu-gltf-rust-plan.md`, `renderer-bounds-invariant.md` | **Pointers only**, owned by OxidANT (decision D6) |
| `docs/source/` | The site: the pages above plus `README.md`, `webgpu_demo.md`, `wsl2_vulkan.rst`, `literature.md`; a new page goes into `index.rst`'s toctree |
| `scripts/agentic-loop/README.md` | The agentic loop's consumer half: config, runners, prompt overlays |

When you change build behaviour, update `docs/source/getting_started.md` and this file in the same change, and
`README.md` only when its quick start or highlights change.
