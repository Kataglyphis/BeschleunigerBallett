<div align="center">
  <a href="https://jonasheinle.de">
    <img src="images/logo.svg" alt="BeschleunigerBallett logo: a ballerina ant on the RGB hello triangle" width="200" />
  </a>

  <h1>BeschleunigerBallett</h1>

  <h4>Experimental graphics engine and renderer playground for Vulkan, a Rust WebGPU sibling renderer, modern CMake,
  testing, packaging, and Rust integration.</h4>
</div>

<!-- readme-badges:start -->
<table align="center">
<tr><td align="right"><b>Build</b></td><td><a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/linux-x64.yml"><img alt="Linux x64" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/linux-x64.yml?branch=develop&amp;label=Linux%20x64&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/linux-arm64.yml"><img alt="Linux arm64" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/linux-arm64.yml?branch=develop&amp;label=Linux%20arm64&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/linux-riscv64.yml"><img alt="Linux riscv64" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/linux-riscv64.yml?branch=develop&amp;label=Linux%20riscv64&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/windows-x64.yml"><img alt="Windows x64" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/windows-x64.yml?branch=develop&amp;label=Windows%20x64&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/windows-arm64-cross.yml"><img alt="Windows arm64" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/windows-arm64-cross.yml?branch=develop&amp;label=Windows%20arm64&amp;style=flat-square"></a></td></tr>
<tr><td align="right"><b>Release</b></td><td><a href="https://github.com/Kataglyphis/BeschleunigerBallett/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Kataglyphis/BeschleunigerBallett?label=Latest%20release&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/on-request.yml"><img alt="On request" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/on-request.yml?branch=develop&amp;label=On%20request&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/release.yml"><img alt="Release" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/release.yml?branch=main&amp;label=Release&amp;style=flat-square"></a></td></tr>
<tr><td align="right"><b>Quality</b></td><td><a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/lint-gates.yml"><img alt="Lint gates" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/lint-gates.yml?branch=develop&amp;label=Lint%20gates&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/submodule-pins.yml"><img alt="Submodule pins" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/submodule-pins.yml?branch=develop&amp;label=Submodule%20pins&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/code-quality-report.yml"><img alt="Code quality" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/code-quality-report.yml?branch=develop&amp;label=Code%20quality&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/mutation-gates.yml"><img alt="Mutation gates" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/mutation-gates.yml?branch=develop&amp;label=Mutation%20gates&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/python-static.yml"><img alt="Python static" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/python-static.yml?branch=develop&amp;label=Python%20static&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/powershell-quality.yml"><img alt="PowerShell" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/powershell-quality.yml?branch=develop&amp;label=PowerShell&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/fuzz.yml"><img alt="Fuzzing" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/fuzz.yml?branch=develop&amp;label=Fuzzing&amp;style=flat-square"></a></td></tr>
<tr><td align="right"><b>Security</b></td><td><a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/security-audit.yml"><img alt="Security audit" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/security-audit.yml?branch=develop&amp;label=Security%20audit&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/codeql.yml"><img alt="CodeQL" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/codeql.yml?branch=main&amp;label=CodeQL&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/dependency-graph/auto-submission"><img alt="Dependency graph" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/dependency-graph/auto-submission?label=Dependency%20graph&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/renovate-entrypoint.yml"><img alt="Renovate" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/renovate-entrypoint.yml?branch=develop&amp;label=Renovate&amp;style=flat-square"></a></td></tr>
<tr><td align="right"><b>Tools</b></td><td><a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/nightly.yml"><img alt="Nightly" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/nightly.yml?branch=develop&amp;label=Nightly&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/python-refactor.yml"><img alt="Refactor preview" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/python-refactor.yml?branch=develop&amp;label=Refactor%20preview&amp;style=flat-square"></a> <a href="https://github.com/Kataglyphis/BeschleunigerBallett/actions/workflows/retry-disk-refusal.yml"><img alt="Disk retry" src="https://img.shields.io/github/actions/workflow/status/Kataglyphis/BeschleunigerBallett/retry-disk-refusal.yml?branch=develop&amp;label=Disk%20retry&amp;style=flat-square"></a></td></tr>
<tr><td align="right"><b>Community</b></td><td><a href="https://github.com/Kataglyphis/BeschleunigerBallett"><img alt="Top language" src="https://img.shields.io/github/languages/top/Kataglyphis/BeschleunigerBallett?style=flat-square"></a> <a href="https://www.youtube.com/channel/UC3LZiH4sZzzaVBCUV8knYeg"><img alt="YouTube" src="https://img.shields.io/badge/YouTube-Kataglyphis-FF0000?logo=youtube&amp;logoColor=white&amp;style=flat-square"></a> <a href="https://twitter.com/Cataglyphis_"><img alt="X" src="https://img.shields.io/badge/X-@Cataglyphis__-000000?logo=x&amp;logoColor=white&amp;style=flat-square"></a> <a href="https://www.paypal.com/donate/?hosted_button_id=BX9AVVES2P9LN"><img alt="Donate" src="https://img.shields.io/badge/Donate-PayPal-00457C?logo=paypal&amp;logoColor=white&amp;style=flat-square"></a></td></tr>
</table>
<!-- readme-badges:end -->

[**Docs site**](https://beschleunigerballette.jonasheinle.de/)

[![The WebGPU demo's editor in a browser, path tracing the Colosseum](images/webgpu-editor.webp)](https://beschleunigerballette.jonasheinle.de/webgpu-demo/?scene=Colosseum)

BeschleunigerBallett is a renderer and graphics-engine playground used to explore modern graphics APIs and the
surrounding engineering workflow. The repository combines a C++23-modules Vulkan engine, a companion Rust WebGPU
renderer (native + browser), build automation, packaging, testing, documentation, and Rust integration.

## Highlights

- **Vulkan renderer in C++23 modules:** forward, deferred, ray traced and path traced. PBR, glTF animation, soft
  cascaded shadows. A photo or a computed sky, clouds, height fog with sun shafts. FXAA, temporal anti-aliasing.
- **A docked Dear ImGui editor:** outliner, model library, inspector, a profiler with per-pass GPU timings, DPI-aware; F1 hides it.
- **Fail-fast engine plumbing:** VMA memory, async uploads, a persisted `VkPipelineCache`, exceptions disabled project-wide.
- **A Rust WebGPU sibling renderer** from [OxidANT](https://github.com/Kataglyphis/OxidANT), native and
  [in the browser](https://beschleunigerballette.jonasheinle.de/webgpu_demo.html), sharing OxidANT's shader math.
- **OBJ and glTF 2.0/GLB scenes** from [AssetANT](https://github.com/Kataglyphis/AssetANT), pinned by SHA-256 in `Resources/assets.lock`.
- **Five CI lanes and the tooling:** Linux x64, arm64, riscv64, Windows x64, arm64. GPU suites render on llvmpipe and
  lavapipe. CMake presets, coverage, benchmarks, fuzzing, CPack and MSIX with every licence, Sphinx and Doxygen.

## Quick start

```bash
git clone --recurse-submodules --branch develop https://github.com/Kataglyphis/BeschleunigerBallett.git
cd BeschleunigerBallett
bash third_party/ANTfrastructure/linux/scripts/run-in-ci-image.sh . -- bash -c \
  'bash scripts/linux/cmake-configure-build.sh --preset linux-debug-clang && bash scripts/linux/run-ctest.sh'
```

This runs in the family's Linux CI image through Docker or nerdctl. The wrapper compiles the Slang shaders before
the build; a bare `cmake --build` compiles none.
On Windows, build in the toolchain container instead (Stevedore):
`pwsh -ExecutionPolicy Bypass -File .\scripts\windows\Build-Windows-Container.ps1`.
Prerequisites, both platforms, the scenes, packaging and troubleshooting:
[docs/source/getting_started.md](docs/source/getting_started.md).

## Documentation

| Topic | Read |
| --- | --- |
| Getting started: prerequisites, Linux, Windows, containers, packaging, troubleshooting | [docs/source/getting_started.md](docs/source/getting_started.md) |
| The scenes, how they are fetched, and their licences | [docs/source/getting_started.md § Scenes](docs/source/getting_started.md#scenes) |
| Project overview: scope, repository map | [docs/source/README.md](docs/source/README.md) |
| Building the docs site, the C++ API reference, Graphviz | [docs/source/documentation_workflow.md](docs/source/documentation_workflow.md) |
| The C++ API reference (Doxygen, on the docs site) | [API reference](https://beschleunigerballette.jonasheinle.de/api/library_root.html) |
| The include graph of each source file | [Include graphs](https://beschleunigerballette.jonasheinle.de/graphviz_files.html) |
| The WebGPU demo in the browser | [docs/source/webgpu_demo.md](docs/source/webgpu_demo.md) |
| WSL2 with an NVIDIA GPU | [docs/source/wsl2_vulkan.rst](docs/source/wsl2_vulkan.rst) |
| Shaders: Slang to SPIR-V/WGSL, module names and ARM source/output proof | [docs/source/shader-build-pipeline.md](docs/source/shader-build-pipeline.md) |
| One Slang source for both renderers | [docs/source/shader-sharing.md](docs/source/shader-sharing.md) |
| Shared shader modules, one line each | [docs/source/shader-modules.md](docs/source/shader-modules.md) |
| Model loading | [docs/source/model-loading.md](docs/source/model-loading.md) |
| Model formats: the OBJ and glTF readers | [docs/source/model-formats.md](docs/source/model-formats.md) |
| Async model loading, multi-mesh files | [docs/source/async-model-loading.md](docs/source/async-model-loading.md) |
| glTF animation: the clock, the pose pass, the traced modes | [docs/source/animation.md](docs/source/animation.md) |
| Path tracing | [docs/source/path-tracing.md](docs/source/path-tracing.md) |
| Render scale, SSAO, exposure, bloom, tonemap | [docs/source/post-processing.md](docs/source/post-processing.md) |
| Ray-traced shadows and ambient occlusion in the deferred path | [docs/source/traced-occlusion.md](docs/source/traced-occlusion.md) |
| Debug views, debug lines, wireframe, GPU memory | [docs/source/debug-views.md](docs/source/debug-views.md) |
| Volumetric clouds | [docs/source/clouds.md](docs/source/clouds.md) |
| Height fog and the sun's shafts in it | [docs/source/fog.md](docs/source/fog.md) |
| Sparks and smoke | [docs/source/particles.md](docs/source/particles.md) |
| Occlusion culling and indirect draws | [docs/source/occlusion-culling.md](docs/source/occlusion-culling.md) |
| Levels of detail: far meshes with fewer triangles | [docs/source/levels-of-detail.md](docs/source/levels-of-detail.md) |
| Running the GPU golden tests | [docs/source/gpu-golden-testing.md](docs/source/gpu-golden-testing.md) |
| Writing a golden test | [docs/source/golden-tests-writing.md](docs/source/golden-tests-writing.md) |
| Synchronization validation, device loss | [docs/source/gpu-validation.md](docs/source/gpu-validation.md) |
| clang-format, clang-tidy, cmake-format and Windows test fixtures | [docs/source/code-quality.md](docs/source/code-quality.md) |
| Conventions: wrappers, modules, engine and script rules, test traps | [docs/source/conventions.md](docs/source/conventions.md) |
| Quality reports, Ruff, ty, PowerShell lint | [quality tooling](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/code-quality-tooling.md) |
| The container build's transports and caches | [docs/source/container-build-caching.md](docs/source/container-build-caching.md) |
| Changing the C++ renderer, step by step | [docs/source/cpp-renderer-improvements.md](docs/source/cpp-renderer-improvements.md) |
| Colour-space audit | [docs/source/webgpu-srgb-audit.md](docs/source/webgpu-srgb-audit.md) |
| The Rust renderer's roadmap | [OxidANT](https://github.com/Kataglyphis/OxidANT/blob/develop/crates/webgpu_renderer/docs/webgpu-renderer-roadmap.md) |
| Third-party licences | [docs/source/LICENSES-README.md](docs/source/LICENSES-README.md) |
| Literature: tutorials and papers behind the renderer | [docs/source/literature.md](docs/source/literature.md) |
| Rules and commands for agents and contributors | [AGENTS.md](AGENTS.md) |
| What CI runs, and what it does not | [docs/source/ci.md](docs/source/ci.md) |
| Build images, CI actions and shared scripts (ANTfrastructure) | [docs/INDEX.md](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/INDEX.md) |
| Known work | [BACKLOG.md](BACKLOG.md) |
| Changes | [CHANGELOG.md](CHANGELOG.md) |

## Contributing and contact

BeschleunigerBallett is one of the [Kataglyphis repositories](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/repository-family.md),
which share one way to contribute and one contact. Licence: MIT, see [LICENSE](LICENSE).
