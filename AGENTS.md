# AGENTS.md

Rules and commands for agents and contributors in BeschleunigerBallett. The linked pages hold the why;
[`conventions.md`](docs/source/conventions.md) holds the detail behind § 4.

## 1. What this project is

A graphics-engine playground: a Vulkan renderer in C++23 modules and C17, with a Rust WebGPU sibling
renderer from OxidANT. It builds with CMake presets and links Rust through Corrosion. The program is
`BeschleunigerBallett`.

| Path | What lives there |
| --- | --- |
| `Src/` | `Src/GraphicsEngineVulkan/` (the Vulkan engine), `Src/shared/` (frontend, scene, ImGui, util), `Src/KomputePlayground/`, `Src/VulkanHeaderModule/` (`vulkan.hpp` compiled once, Clang only) |
| `Test/` | `commit/VulkanEngine/` (`commitTestSuite.exe`: CPU suites, `GoldenRender.*`, `Integration.*`), `compile/`, `fuzz/`, `perf/` (`perfTestSuite`) |
| `Resources/ShadersSlang/` | Vulkan and test Slang, and `shader-manifest.json`, which imports OxidANT's |
| `cmake/` | This project's build policy only |
| `scripts/linux/`, `scripts/windows/` | Thin [wrappers](docs/source/conventions.md#the-wrappers) over hub drivers, and this project's payload |
| `third_party/OxidANT/` | The Rust side (`crates/`) and the shared and WebGPU Slang (`shaders/`) |
| `third_party/ANTfrastructure/` | The hub submodule: every reusable script, module and doc |

The scenes and the skybox are AssetANT release archives, pinned by SHA-256 in `Resources/assets.lock` and
`Resources/skyboxes.lock`. Never commit a scene and never use LFS: a changed scene is a new AssetANT
release and a new lock line ([scenes](docs/source/getting_started.md#scenes)).

## 2. What ANTfrastructure owns — links only

Start at the hub's [INDEX](third_party/ANTfrastructure/docs/INDEX.md): it maps each topic to its page.
Follow the [rules for every family repository](third_party/ANTfrastructure/AGENTS.md#rules-for-every-family-repository):
reuse the hub first, one-line why-comments, `rg`, PRs against `develop`, Renovate, local runs in the image.

| Topic | Where |
| --- | --- |
| Wiring this repo to the hub; calling conventions | [adopting-in-a-new-project](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md) |
| The Windows image and container builds | [windows-builds](third_party/ANTfrastructure/docs/windows-builds.md), [container performance](third_party/ANTfrastructure/docs/windows-container-build-performance.md), [sccache](third_party/ANTfrastructure/docs/sccache-standard.md), [arm64 cross](third_party/ANTfrastructure/docs/windows-cross-builds.md) |
| The Linux image locally, WSL sizing, Windows-on-Arm | [linux-containers-on-windows](third_party/ANTfrastructure/docs/linux-containers-on-windows.md), [windows-on-arm-dev-host](third_party/ANTfrastructure/docs/windows-on-arm-dev-host.md) |
| CI lanes, releases, CI status with `gh` | [branch-and-release-strategy](third_party/ANTfrastructure/docs/branch-and-release-strategy.md), [ci-build-triggers](third_party/ANTfrastructure/docs/ci-build-triggers.md), [github-cli-pipeline-monitoring](third_party/ANTfrastructure/docs/github-cli-pipeline-monitoring.md) |
| Dependency upgrades, branch tips | [dependency-updates](third_party/ANTfrastructure/docs/dependency-updates.md), [submodule maintenance](third_party/ANTfrastructure/docs/adopting-in-a-new-project.md#submodule-maintenance) |
| Lint and format rules; the shared CMake modules | [code-quality-tooling](third_party/ANTfrastructure/docs/code-quality-tooling.md), [cmake](third_party/ANTfrastructure/cmake/README.md) |

- `scripts/` holds wrappers: change behaviour in the hub driver.
- `scripts/windows/Resolve-BuildModule.ps1` and `scripts/linux/lib/antfrastructure.sh` are copies of hub templates: change the template, then copy it.
- `scripts/windows/modules/` holds `Compare-Renderer.Common.psm1` only.
- A change spanning both repos pushes the hub first, with the pin bump in the same change: workflows use the hub at `@develop`.

## 3. Critical invariant: submodule pins

Builds are supported only against the recorded gitlinks; `git submodule update --checkout --recursive`
restores them. If you want a drifted submodule, update the gitlink and fix the fallout in the same change.
`submodule-pins.yml` runs the hub's pin suite; it checks no coupling below. By hand:
`$env:ANTFRASTRUCTURE_PIN_CHECK_REPO_ROOT = $PWD; Invoke-Pester third_party/ANTfrastructure/shared/windows/tests/Submodule.Pins.Tests.ps1`.

- The hub's `FamilyDependencies.cmake` pins Abseil. Its declaration wins, so it must stay at or above
  FuzzTest's `absl_TAG`; the hub's `KataglyphisFuzzTest.cmake` fails the configure below it. They are equal: raise
  the hub's pin before a FuzzTest Abseil bump.
- Shared and WebGPU Slang changes happen in OxidANT, then this repo moves its pin.
- The clang-cl `-fms-compatibility-version` pin in the hub names the image's VC Tools: bump them together.
- Upgrade dependencies only through the Renovate App's PRs or `bash ./scripts/linux/renovate-local.sh` from WSL, never `git submodule update --remote`.

## 4. Pitfalls specific to this project

Each rule's detail: [`conventions.md`](docs/source/conventions.md), unless another page is named.

- On Windows, build only in the container (`Build-Windows-Container.ps1`), never with CMake, Ninja or MSBuild on the host.
- Pick a preset; host CMake cannot read `CMakePresets.json`.
- Pass `-FreshContainer` after deleting a root file or changing a C++23 module interface.
- Never weaken the container script's check that every executable reached the host.
- The Slang pre-build failure is fatal; pass `--allow-prebuild-failure` only on purpose.
- Build, test and lint scripts refuse a host run. Use `scripts/linux/run-in-container.sh`: it keeps `/build`,
  `/cargo` and both [sccache levels](third_party/ANTfrastructure/docs/sccache-standard.md#local-container-runs).
  GCC builds take `--parallel 2` at most.
- Keep coverage off for the ClangCL presets; Linux measures coverage.
- Under ClangCL, use `find_if`, never `find`, `count` or `remove`, on a struct with a defaulted `==`.
- Only the `linux-debug-tsan-*` presets find data races. Keep UBSan beside ASan on Windows.
- Keep the old `GraphicsEngine` identity in the MSI, the MSIX and `Src/GraphicsEngineVulkan/`.
- Find installed files from the program's own location (`Src/shared/util/InstallPaths.hpp`), never the working directory.
- Keep the cloud-volume module named `noise_volume.slang`.
- Debug builds need the Vulkan validation layers on the host.
- Exceptions are off: check Vulkan results with `vkCheck`. `ASSERT_VULKAN` is retired.
- Build pipelines with `kataglyphis.vulkan.pipeline_builder`; every pass uses dynamic rendering and sync2 barriers.
- A scene pass takes `VulkanRenderer::sceneExtent()`, never the swapchain's extent.
- Allocate through VMA; `VulkanBuffer` and `VulkanImage` are move-only.
- Every `pName` is `"main"`. Invert a fullscreen uv only with `fullscreen_uv_to_ndc`.
- Screen-space code derives from `projection` and `inv_projection`.
- Every `.ps1` and `.psm1` declares `#requires -Version 7.0`; launch with `pwsh`, never `powershell`.
- Name scripts PascalCase `Verb-Noun`, Pester suites `<Subject>.Tests.ps1`, modules `<Area>.Common.psm1`, Bash kebab-case.
- A behaviour fix arrives with a test that would have caught it; adding tests is always in scope.
- GPU suites skip in the container; after a rendering change, run them on the host.
- Run `Invoke-SyncValidation.ps1` after touching render passes, barriers or frames in flight.
- Refactor the renderer with the host loop of [`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md) ([steps](docs/source/cpp-renderer-improvements.md)).
- A product warning is an error. Never raise a row in `scripts/linux/warning-census.txt` ([code quality](docs/source/code-quality.md)).
- clang-format is a failing gate, graded by the hub's pinned LLVM.
- `BuildIntegrity` reads comments too: search its suites for a file's name before rewording one.
- The fuzz suite is one ctest-registered `fuzzTestSuite` from the hub's `KataglyphisFuzzTest.cmake`; never link `VulkanEngineCore` into it.
- Never gate timings. Keep `Compare-RendererPixels.ps1`'s thresholds and exit codes.

## 5. Build, run, test

"CI image" means `bash third_party/ANTfrastructure/linux/scripts/run-in-ci-image.sh . -- <command>`.

| Task | Command | Runs in |
| --- | --- | --- |
| Linux build | `bash scripts/linux/cmake-configure-build.sh --preset linux-debug-clang` | CI image |
| Linux tests | `bash scripts/linux/run-ctest.sh` | CI image |
| Linux build, persistent volumes | `scripts/linux/run-in-container.sh bash ./scripts/linux/cmake-configure-build.sh --preset linux-debug-clang --build-dir /build/debug` | host |
| Lint gates | `bash scripts/linux/run-lint-gates.sh` | CI image |
| Dependency report | `bash ./scripts/linux/renovate-local.sh` | WSL |
| Version bump | `bash ./scripts/linux/bump-version.sh <x.y.z>` | host |
| Windows build | `pwsh -ExecutionPolicy Bypass -File .\scripts\windows\Build-Windows-Container.ps1 -Configurations "clangcl-debug"` | Windows host |
| Windows run | `.\scripts\windows\Invoke-ClangClDebug.ps1` (or `Profile`, `Release`), from the repo root | Windows host |
| Windows tests | `.\build-clangcl-debug\commitTestSuite.exe` | Windows host |
| Sync validation | `pwsh -ExecutionPolicy Bypass -File .\scripts\windows\Invoke-SyncValidation.ps1` | Windows host |
| Shaders | `pwsh -File .\scripts\windows\Build-SlangShaders.ps1` | Windows host |

- `-RunTests` adds the CPU suites to a container build. Artifacts return into `build-clangcl-<config>\`.
- Run `git config blame.ignoreRevsFile .git-blame-ignore-revs` once per clone.
- Now and then run `clangcl-profile`, sync validation and `Test-AllConfigs.ps1`.
- The version is `VERSION.txt`. Before a push to `main`, raise it and give it a `CHANGELOG.md` section.
- A change's entry goes into `changelog.d/` ([how](third_party/ANTfrastructure/docs/changelog-entries.md)).
- A push or PR runs the gates, `clang-tests` and `gcc`. `nightly.yml` runs the rest. `[ci windows]`, `[ci arm64]` or `[ci riscv64]` add lanes. `main` releases. No lane has a GPU.

Program: `BeschleunigerBallett`. [`ci.md`](docs/source/ci.md) describes each workflow. Lanes:
`linux-x64.yml`, `reusable-linux.yml`, `linux-arm64.yml`, `linux-riscv64.yml`, `windows-x64.yml`,
`windows-arm64-cross.yml`, `on-request.yml`, `nightly.yml`, `release.yml`, `fuzz.yml`, `retry-disk-refusal.yml`. Gates:
`lint-gates.yml`, `powershell-quality.yml`, `python-static.yml`, `python-refactor.yml`,
`mutation-gates.yml`, `code-quality-report.yml`, `security-audit.yml`, `submodule-pins.yml`,
`renovate-entrypoint.yml`, `codeql.yml`.

## 6. Docs owned by this repo

A build change updates `getting_started.md` and this file in the same commit. A new page gets a
row in the README's table. The sidebar comes from it. Open work lives only in `BACKLOG.md`.

| Page | Topic |
| --- | --- |
| [`README.md`](README.md) | The front page |
| [`getting_started.md`](docs/source/getting_started.md) | Presets, scenes, running, packaging |
| [`conventions.md`](docs/source/conventions.md) | Wrappers, modules, engine and script rules, test traps |
| [`ci.md`](docs/source/ci.md) | Every lane, the release, the docs site, the lint gates |
| [`gpu-golden-testing.md`](docs/source/gpu-golden-testing.md), [`golden-tests-writing.md`](docs/source/golden-tests-writing.md), [`gpu-validation.md`](docs/source/gpu-validation.md), [`cpp-renderer-improvements.md`](docs/source/cpp-renderer-improvements.md) | GPU suites and the host loop; writing one; sync validation, device loss; changing the renderer |
| [`shader-build-pipeline.md`](docs/source/shader-build-pipeline.md), [`shader-sharing.md`](docs/source/shader-sharing.md), [`shader-modules.md`](docs/source/shader-modules.md) | The Slang build; one source for both renderers |
| [`model-loading.md`](docs/source/model-loading.md), [`model-formats.md`](docs/source/model-formats.md), [`async-model-loading.md`](docs/source/async-model-loading.md), [`animation.md`](docs/source/animation.md), [`path-tracing.md`](docs/source/path-tracing.md), [`clouds.md`](docs/source/clouds.md), [`fog.md`](docs/source/fog.md), [`particles.md`](docs/source/particles.md), [`occlusion-culling.md`](docs/source/occlusion-culling.md), [`post-processing.md`](docs/source/post-processing.md), [`debug-views.md`](docs/source/debug-views.md), [`traced-occlusion.md`](docs/source/traced-occlusion.md) | One subsystem each |
| [`code-quality.md`](docs/source/code-quality.md), [`container-build-caching.md`](docs/source/container-build-caching.md) | Format, tidy, warnings; container builds |
| [`documentation_workflow.md`](docs/source/documentation_workflow.md) | The docs site and the WebGPU demo |
