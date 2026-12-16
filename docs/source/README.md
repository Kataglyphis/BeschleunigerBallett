# Project Overview

BeschleunigerBallett is a renderer and graphics-engine playground for Vulkan, a companion Rust WebGPU renderer, modern CMake, testing, packaging and Rust integration. These pages cover the build and maintenance workflow around the engine, not only its rendering features.

## What is in Scope?

- Vulkan renderer (C++23 modules) with forward + deferred rasterization, ray tracing, path tracing, PBR, cascaded shadow maps (consumed by both lighting paths), skybox, volumetric clouds, OBJ and glTF 2.0/GLB loading, and mip mapping
- VMA-backed memory, async uploads through a staging ring, a persisted `VkPipelineCache`, and fail-fast Vulkan error handling (exceptions are disabled project-wide)
- Companion Rust WebGPU renderer (`third_party/OxidANT/crates/webgpu_renderer`): glTF 2.0/GLB, PBR + IBL, CSM, SSAO, bloom, skinning, animations, LOD — runs natively and in the browser; shares Slang shader sources with the C++ Vulkan renderer (see [`shader-sharing.md`](shader-sharing.md))
- Tooling: CMake presets, CI, code coverage, benchmarking, fuzzing (targets for OBJ and glTF parsing, texture decoding, the shader-file reader and the scene config), packaging, Sphinx, Doxygen, Graphviz
- Linux and Windows as the primary development targets

## Repository Map

| Path | Purpose |
| --- | --- |
| `Src/` | Engine and renderer source code |
| `Resources/` | Shaders, textures, test models, and `assets.lock`, which pins the scenes (see *Scenes* in [Getting Started](getting_started.md)) |
| `cmake/` | This project's CMake policy on top of ANTfrastructure's modules |
| `scripts/linux/` | Linux build, test, coverage, analysis, and docs helpers |
| `scripts/windows/` | Windows build, run and validation helpers |
| `Test/` | Tests |
| `docs/source/` | This site: the guides, roadmaps, audits and pipeline notes; the Docs table in `AGENTS.md` lists them |
| `docs/packaging/` | The Linux desktop entry and AppStream file the packages install |
| `Documents/` | Generated PDF and other reference artifacts |
| `third_party/` | Third-party dependencies and submodules |

## Supported Environments

- C++23 and C17 toolchains
- CMake 4.1 or newer
- Vulkan SDK 1.4 compatible environment for Vulkan builds
- A Rust toolchain: every build links OxidANT's cxx bridge through Corrosion

## Open work

All open work is in [`BACKLOG.md`](https://github.com/Kataglyphis/BeschleunigerBallett/blob/develop/BACKLOG.md).
