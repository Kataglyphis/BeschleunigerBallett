# Licences of the open-source dependencies

The open-source dependencies of this repository and their licences. Nothing under `third_party/` is vendored.
This page names no commit and no version, because each is pinned in one other place:

| What | Where its pin is |
|---|---|
| The submodules under `third_party/` | the gitlink, which `git submodule status` prints |
| abseil-cpp, googletest, Corrosion | `third_party/ANTfrastructure/cmake/FamilyDependencies.cmake` |
| ANTLR4's C++ runtime, RE2 | `third_party/FUZZTEST/cmake/BuildDependencies.cmake` |
| The Rust crates | `third_party/OxidANT/Cargo.lock` |

Every licence below was read in the cited file at the pinned commit, or in the `license` field of the crate at its
locked version. For legally binding terms, the cited licence file itself is authoritative.

When a pin moves, compare the licence file of both commits. Change this page only when the licence differs:

```bash
git -C third_party/SPDLOG diff <old> <new> -- LICENSE
```

## What every package ships

Every package (DEB, TGZ, AppImage, ZIP, MSI, NSIS, MSIX) installs these under
`share/licenses/BeschleunigerBallett/` (`/usr/share/...` in the DEB):

- `LICENSE`: the project's own text (ANTfrastructure's `CPackCommon`).
- `third_party/<component>/`: the original license file of each library the engine
  links and of Dear ImGui's fonts, as `licenses/third-party-licenses.txt` maps them;
  `cmake/ThirdPartyLicenses.cmake` installs that list and fails the configure on a
  missing or empty source. Abseil's comes from its FetchContent checkout.
- `runtime/`, in the Linux packages only: `THIRD-PARTY-NOTICES.txt` lists the C and C++ runtime that they carry for
  older hosts, with its texts and the source of exactly the shipped version. `cmake/RuntimeNotices.cmake` runs the hub's
  reader on the finished tree. glibc takes its version, text and source from the image's Debian package. The GCC runtime
  has a row in `licenses/linux-runtime.json`, named by its `id` in ANTfrastructure's
  [license catalogue](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/native-license-catalogue.md).
  A library with neither stops the package, and `check-deb-layout.sh` compares the list with the libraries.
- `cargo/`: the original texts of every crate in `kataglyphis_cxx_bridge`'s normal graph
  for the Rust target Corrosion builds, plus any text OxidANT's policy adds to a crate for
  code it follows (meshoptimizer's with `kataglyphis_assets`), with a `manifest.json` of
  names, versions, sources and SHA-256s. `cmake/CargoLicenses.cmake` stages them with ANTfrastructure's
  `stage-cargo-licenses.py` and OxidANT's reviewed `third_party/OxidANT/packaging/cargo-license-policy.json`.
  A Windows checkout made before OxidANT pinned `LICENSE` to LF fails with
  `policy source SHA-256 mismatch`; re-checkout `third_party/OxidANT/LICENSE`.

Dear ImGui carries no texts for its fonts, so `licenses/fonts/` holds the ones each
font's name table names, copied unchanged. The Apache text is the one of the hub's license catalogue.
`licenses/imgui-fonts.NOTICE` records each font's copyright, its license and the source and SHA-256 of every text. The Sponza scene's
texts sit beside the model. The skybox, AssetANT's `kloofendal_43d_clear_puresky` (Greg Zaal, Poly Haven, CC0 1.0),
carries its `ATTRIBUTION.txt` and `LICENSES/` in `Resources/Textures/Skybox/kloofendal_43d_clear_puresky`, and
`licenses/CC0-1.0.txt` and `licenses/kloofendal_43d_clear_puresky.NOTICE` (the same files) go under `share/licenses/` too. For the MSVC runtime DLLs,
every Windows package (ZIP, MSI, NSIS, the portable bundle and the MSIX staged from it) carries
licenses/msvc-runtime/Redist.txt (generated, not in the tree) and `README.txt` at the install root beside `bin/`, not under
`share/licenses/BeschleunigerBallett/`. ANTfrastructure's `CPackCommon` installs both and appends the
notice to the MSI licence page, and its `New-PortableBundle` checks the CPack MSI and ZIP for
them; the wording is the hub's draft
([the MSVC runtime notice](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/third-party-licenses.md#the-msvc-runtime-notice)).

## Git submodules under `third_party/`

| Project | Licence (per licence file) | File | In the packages |
|---|---|---|---|
| [glm](https://github.com/g-truc/glm) | Dual: "The Happy Bunny License or MIT License" | `third_party/GLM/copying.txt` | yes |
| [imgui](https://github.com/ocornut/imgui) | MIT | `third_party/IMGUI/LICENSE.txt` | yes |
| [stb](https://github.com/nothings/stb) | Public domain, most libraries also MIT (your choice); the two headers used here, `stb_image.h` and `stb_image_write.h`, offer both | `third_party/STB/LICENSE`; the licence blocks at the end of `third_party/STB/stb_image.h` and `third_party/STB/stb_image_write.h` | yes |
| [glfw](https://github.com/glfw/glfw) | zlib/libpng licence text | `third_party/GLFW/LICENSE.md` | yes |
| [Vulkan Memory Allocator (VMA)](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | MIT licence text (Copyright AMD) | `third_party/VULKAN_MEMORY_ALLOCATOR/LICENSE.txt` | yes |
| [nlohmann/json](https://github.com/nlohmann/json) | MIT; its headers also hold Hedley (CC0-1.0), a part of Abseil (Apache-2.0) and MIT code of other authors | `third_party/NLOHMANN_JSON/LICENSE.MIT`; the section "License" of `third_party/NLOHMANN_JSON/README.md` | yes |
| [spdlog](https://github.com/gabime/spdlog) | MIT; contains a bundled {fmt} (MIT) | `third_party/SPDLOG/LICENSE`; `third_party/SPDLOG/include/spdlog/fmt/bundled/fmt.license.rst` | yes |
| [google/benchmark](https://github.com/google/benchmark) | Apache-2.0 | `third_party/GOOGLE_BENCHMARK/LICENSE` | no, only the perf suite uses it |
| [google/fuzztest](https://github.com/google/fuzztest) | Apache-2.0; notices of their own for `fuzztest/internal/domains/rune.*` (Lucent) and `grammar_codegen/generated_antlr_parser/*` (BSD-3-Clause) | `third_party/FUZZTEST/LICENSE` | no, only the fuzz suite uses it |
| [kompute](https://github.com/KomputeProject/kompute) | Apache-2.0 | `third_party/KOMPUTE/LICENSE` | no, only the optional playground uses it |

`KATAGLYPHIS_BUILD_KOMPUTE_PLAYGROUND=ON` builds the playground, as the Linux CI job `clang-tests` does. Kompute then
fetches {fmt} (MIT).

## Dependencies via FetchContent

They are not checked in. Each checkout lies in the build tree under `_deps/<name>-src/`, with its licence file at the root.

| Project | Licence (per licence file) | File | In the packages |
|---|---|---|---|
| [abseil-cpp](https://github.com/abseil/abseil-cpp) | Apache-2.0 | `LICENSE` | yes |
| [googletest](https://github.com/google/googletest) | BSD-3-Clause licence text (Copyright Google Inc.) | `LICENSE` | no, only with `BUILD_TESTING` |
| [Corrosion](https://github.com/corrosion-rs/corrosion) | MIT | `LICENSE` | no, a build tool |
| [ANTLR4's C++ runtime](https://github.com/antlr/antlr4) | BSD-3-Clause licence text (The ANTLR Project) | `LICENSE.txt` | no, FuzzTest fetches it |
| [RE2](https://github.com/google/re2) | BSD-3-Clause licence text (The RE2 Authors) | `LICENSE` | no, FuzzTest fetches it |

## Internal, project-specific submodules

| Project | Licence | Source |
|---|---|---|
| [OxidANT](https://github.com/Kataglyphis/OxidANT) | MIT (Copyright (c) 2025 Kataglyphis) | `third_party/OxidANT/LICENSE`; `license = "MIT"` in `third_party/OxidANT/Cargo.toml` |
| [ANTfrastructure](https://github.com/Kataglyphis/ANTfrastructure) | MIT (Copyright (c) 2024 Jonas Heinle) | `third_party/ANTfrastructure/LICENSE`; its own files' SPDX headers and its images' OCI labels say the same |

## Rust crates

The packages hold the crates that the C++ bridge (`kataglyphis_cxx_bridge`) uses, and the docs site's demo those of
OxidANT's renderer. The `manifest.json` beside the staged texts lists all of them with versions, sources and SHA-256s;
`third_party/OxidANT/packaging/cargo-license-policy.json` holds the reviewed exceptions.

The direct dependencies of the bridge, the renderer and the two crates they share, `assets` and `render_core`:

| Licence (`license` field) | Crates |
|---|---|
| MIT OR Apache-2.0 | anyhow, cxx, egui, egui-wgpu, egui-winit, glam, gltf, image, js-sys, log, pollster, wasm-bindgen, wasm-bindgen-futures, web-sys, wgpu |
| The same choice in the older notation, with a slash for the OR | console_error_panic_hook, console_log |
| Zlib OR Apache-2.0 OR MIT | bytemuck |
| Apache-2.0, no choice | basisu, ktx2, winit |
| MIT, no choice | ruzstd |
| Zlib AND (MIT OR Apache-2.0) | bevy_mikktspace: the MikkTSpace code it follows is under Zlib, so both conditions apply |

`cargo metadata --format-version 1 --locked` prints the field of each crate in the graph.

## The docs site's WebGPU demo (not in any package)

`scripts/linux/docs-build-web.sh` publishes the Rust renderer as wasm on the docs site, with
third-party works beside it that no package carries:

| Work | Licence | Where its texts go |
|---|---|---|
| Colosseum (`Colosseum-web.glb`, AssetANT's release in OxidANT's `resources/scenes/scenes.lock`): Colosseum by Sulo456 (https://github.com/Sulo456), converted to glTF by AssetANT and its meshes compressed with gltfpack | CC BY 4.0 (AssetANT's assets/Colosseum-web/asset.json (not in the tree)) | the archive's `ATTRIBUTION.txt` and `LICENSES/` (`CC-BY-4.0.txt`, `NOTICE.txt` listing both steps' changes), copied to `webgpu-demo/Colosseum-web/` |
| The skybox (`kloofendal_43d_clear_puresky`, AssetANT's release in the same lock): six cube faces from Greg Zaal's Poly Haven HDRI, which the demo fetches beside its page | CC0 1.0 (AssetANT's assets/kloofendal_43d_clear_puresky/asset.json (not in the tree)) | the archive's `ATTRIBUTION.txt` and `LICENSES/` (`CC0-1.0.txt`, `NOTICE.txt`), copied with the faces to `webgpu-demo/kloofendal_43d_clear_puresky/`; the packages install the same texts from `licenses/` |
| Roboto Medium, Cousine Regular (embedded in the wasm by `third_party/OxidANT/crates/webgpu_renderer/src/ui/fonts.rs`) | Apache-2.0 and OFL-1.1, per each font's name table | OxidANT's `crates/webgpu_renderer/assets/fonts/{NOTICE,Apache-2.0.txt,OFL-1.1.txt}`, copied to `webgpu-demo/fonts/`; the packages ship the same texts |
| Noto Emoji and emoji-icon-font symbol subsets (`NotoEmoji-Subset.ttf`, `EmojiIcon-Subset.ttf`, embedded by the same `fonts.rs`), cut from egui's `epaint_default_fonts` | OFL-1.1 (Noto Emoji, a Modified Version keeping its name) and MIT (emoji-icon-font) | the same `NOTICE`, which names the crate's version and carries the MIT text, and `OFL-1.1.txt`, copied to `webgpu-demo/fonts/` |

`licenses/third-party-licenses.txt` lists what the packages install, so the Colosseum and the fonts' demo copies have no row there; the skybox's row is the packages' own.
The `Colosseum-gltf` and `Colosseum-ktx2` scenes, which `KATAGLYPHIS_FETCH_ALL_ASSETS` fetches for the model picker,
are CC BY 4.0 by the same author and ship nowhere either.

## Toolchain (build time, not shipped)

| Tool | Origin | Licence |
|---|---|---|
| slangc (Slang shader compiler) | From the installed Vulkan SDK (`VULKAN_SDK\Bin` or `PATH`), see `scripts/windows/Build-SlangShaders.ps1` / `scripts/linux/compile-slang-shaders.sh`; not vendored in the repository | Toolchain, not shipped; licence not verifiable from the repository |
