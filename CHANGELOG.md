# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Every push to `main` releases `v<VERSION.txt's version>` from a green build of that commit (`release.yml`),
with this file's `## [<version>]` section as the release notes, so before a merge raise
`VERSION.txt` and turn `## [Unreleased]` into that section. The notes of v1.4.2 and earlier are on
the GitHub releases themselves.

## [Unreleased]

### Changed (2026-12-31, the Clang tests in two jobs)

- `clang-tests` runs as two jobs with half of the tests each, so a pull request waits about 17 minutes less.
- The format check runs before the build. It came after the tests, so a wrong line break took over an hour to show.

### Changed (2026-12-31, source checks run once)

- `BuildIntegrity` runs in `clang-tests` alone on Linux. Its tests read sources, yet GCC, ASan and TSan ran them again, for
  about 50 of the full run's minutes. The one test that compares `offsetof` and `sizeof` with the SPIR-V is now
  `StructLayout.SharedStructOffsetsMatchTheCompiledSpirv`, and every compiler still runs it.

### Added (2026-12-26, glass casts coloured shadows in the traced modes)

- **Light goes through glass to what lies behind it, in the ray tracer and the path tracer**, by hardware rays and by the
  compute BVH. The shadow of a `KHR_materials_transmission` surface has its colour, less what it mirrors and what a body
  absorbs. Up to eight surfaces pass, for the sun, point and spot lights. There are no caustics.
- **The path tracer finds small lamps and bright parts of the sky through clear panes in every sample.** Before, only a
  bounce found them there. The mean stays what the bounces alone find.
- Blended surfaces keep their whole shadow. Raster keeps the whole shadow of glass too, also with traced shadows on.
- OxidANT holds the rules for both renderers ([Path Tracing](docs/source/path-tracing.md#light-through-glass)).

### Added (2026-12-26, GPU particles)

- **Sparks and smoke, simulated, sorted and drawn on the GPU.** The Model tab's PARTICLES section adds up to four emitters
  where the camera looks. They show in every render mode. A scene without one has no pass and no buffer.
- OxidANT holds the kernels, the settings and the clock for both renderers ([Particles](docs/source/particles.md)).

### Added (2026-12-31, materials and lights to edit)

- **The Model tab edits the picked part's material and the scene's lights**, as the Rust editor does. Each row shows in the
  next frame, in every render mode, without a reload. A reset and Ctrl+Z give the file's values back.
- The Sun tab has the switch "Shines". It turns the sun's light off under every sky and keeps its values.
- Edits belong to the loaded glTF scene and are never saved
  ([Getting started](docs/source/getting_started.md#editing-materials-and-lights)).

### Changed (2026-12-31, OxidANT at its develop of today)

- The pin leaves 26 December. The newer shaders ask a traced scene what blocks a ray, which only the coloured shadows above
  can answer.
- **On AMD cards the path tracer keeps the light that glass reflects whole**, and the cloud noise has no seam. OxidANT
  corrected two values that those cards round differently.

### Fixed (2026-12-26, one name for a model on Windows)

- **The model library names its files with forward slashes on every system.** A scan or a drop on Windows gave
  `Models\GltfTest\card.gltf` where the default model and the override say `Models/...`. A path with backslashes still finds
  its row, and saved views keep their file names.
- A Debug build's gap behind every GPU allocation is 513 bytes, not 257: glass made a material longer than the old gap.

### Changed (2026-12-26, Windows' GPU tests run in pairs)

- `Invoke-LavapipeTests.ps1` runs two tests at a time in each of the three jobs, as Linux does. Tests that need the focus or
  the cursor run alone ([GPU golden tests](docs/source/gpu-golden-testing.md#windows-ci-runs-them-on-lavapipe)).

### Added (2026-12-26, glass that light goes through)

- **Glass, frosted panes, coloured bodies and soap films look as their glTF files say**, in all four modes:
  `KHR_materials_transmission`, `KHR_materials_volume` and `KHR_materials_iridescence`. The numbers of the extensions are
  read, their textures are not. OxidANT's shaders hold the rules for both renderers.
- Raster draws glass after the sky, over a picture of what lies behind it. The picture is there only while the scene has
  glass. Of two panes behind one another raster shows the nearer one. The ray tracer and the path tracer follow the light
  through both, bend it and let a body absorb it.
- A material without these extensions looks as before.

### Added (2026-12-26, reflections and bent normals)

- **Smooth surfaces mirror what the picture shows**, on the deferred path. POST has the switch "Reflections" and the slider
  "Mirror roughness". Where a mirrored ray leaves the picture, the sky fills in as before. A device that shows a shader
  too few textures at once, such as a Raspberry Pi 5, keeps the row greyed.
- **"Bent normals" takes the sky's diffuse light from where SSAO finds it open**, on both raster paths.
  A Raspberry Pi 5 has no texture left for it, so the row is grey there.
- Both are off by default and saved with the user's defaults. OxidANT holds the maths for both renderers
  ([Post Processing](docs/source/post-processing.md#reflections)).

## [1.9.0] - 2026-12-29

### Fixed (2026-12-29, the tests on Windows arm64)

- The staged tests carry `Cousine-Regular.ttf`. `AFontInAFolderTheCodePageCannotHoldLoads` copies it and failed on
  windows-11-arm, where no source tree lies beside the tests. The packages always had the font.
- They carry `Roboto-Medium.ttf` too, the editor's own font. Without it the editor drew a wider one, so the menu bar had no
  room for the renderer switch and the inspector grew longer. Two editor tests failed on that.
- The GPU suites run in three jobs beside each other, as on x64. One job reached its limit of 150 minutes after 274 of
  597 tests.

### Changed (2026-12-29, a release is built once)

- `release.yml` with `candidate=true` builds a release on `develop` and keeps its files. `main` then publishes them for
  exactly that commit instead of running every lane again ([how](docs/source/ci.md#the-release)).
- The candidate publishes the docs site, because `main` no longer builds it.

### Fixed (2026-12-28, the nightly run)

- The full round runs two GPU tests at a time again; pull requests stay at four. Path tracing fills the runner's four
  cores alone: with four at a time the suite took 8726 s instead of 5909 s, and five tests ran into their limit of 1500 s.
- The docs' link check leaves out the generated API pages. All their links are of the two kinds it skips, yet it read
  1409 pages a second time. That took more than 16 GB of memory, so the runner was lost; now it takes 0.7 GB and 10 s.

### Changed (2026-12-28, the shaders say that their positions are invariant)

- Three vertex outputs carry `[vk::invariant]`. slangc 2026.24.2 honours it, so the hub's pass over the SPIR-V can go
  once the image ships that compiler. slangc 2026.23.1 ignores it with a warning, and the pass still sets it.

### Fixed (2026-12-27, the GPU suites on Windows)

- They run in three jobs beside each other, after the build. In one job with it they ran into its limit of four hours.
- `AStartViewWaitsForItsSceneAndAnUnreadableFileIsReported` takes a model's path with Windows' separators too.
- The jobs put the compiled shaders where `SharedSlangKernelsMeetTheirVectors` reads them, as the arm64 lane does.
- The jobs fetch the scenes and the sky as a configure does; `AnHdrSurfaceShowsTheSameFrameWithRoomAboveWhite` graded the
  procedural sky. `AClickPicksAPartAndItsHandlesMoveTheModel` places its camera, as a Release build starts at another view.

### 2026-12-27 — Four tests at a time

- The Linux tests run four at a time instead of two, one per core of the runner. On four cores of a Ryzen 9 9950X the 1428
  tests of tier 1 took 956 s instead of 1432 s. One rendering thread per test instead of two made no difference.

### Changed (2026-12-27, gersemi formats the CMake files)

- cmake-format is gone here: it has no maintainer, and every repository of the family uses gersemi. The CMake files are laid
  out anew and do the same.
- The ANTfrastructure pin moves on, so the shared pre-commit hook runs gersemi too.

### Fixed (2026-12-27, the release build)

- The optimized Linux builds compile again: the list of graphics cards uses `std::format` instead of `std::snprintf`,
  which no module interface may name there. A test now looks for it.

### Fixed (2026-12-27, the riscv64 and the Windows build)

- The ANTfrastructure pin moves on. The riscv64 build now uses the image's own clang 23, as x64 does; Ubuntu's clang 22
  refused three test files that order a `std::pair`.
- The Windows build takes slangc's version and hash from one file, so it downloads it again. slangc stays at 2026.23.1,
  which wrote the checked-in shaders.

### 2026-12-27 — The same badges as every repository

- The badges follow the hub's one set: the same names in the same order in every repository, and the rest behind
  `All workflows`. A badge turns red only for a run on the default branch.

### 2026-12-27 — A release page says which file you need

- The page of a release opens with a table of the downloads, as OmniAccelerANT's does.

### Changed (2026-12-26, quick tests on a pull request, all tests every night)

- A pull request and a push to `develop` leave out the slow tests that `scripts/nightly-tests.txt` names. The nightly run
  and a release run every test, and now the GUI input sweep too, which ran once a week.
- GCC builds on a pull request; its tests and coverage run at night.
- A push to `develop` skips its Linux x64 build when the merged pull request was green with exactly the same files.

### Fixed (2026-12-26, the monthly GPU-AV run and the culling tests)

- The monthly run failed on twelve tests that draw with occlusion culling. The validation layer measured their draws against
  the buffers of the culling dispatch before them. These tests now run in a step of their own, without the layer's
  descriptor checks ([GPU validation](docs/source/gpu-validation.md)). Every other test keeps the checks.

### Added (2026-12-25, every GPU test under GPU-assisted validation)

- `linux-x64.yml` runs every GPU test with GPU-assisted validation on the second of each month, or by hand with
  `gpu-av-all`. The weekly run covers only a short list.
- Two checks of the validation layer are off in both runs: llvmpipe crashes in the code that they add to our shaders since
  the CI image's last update ([GPU validation](docs/source/gpu-validation.md)).

### Changed (2026-12-27, hub pin)

- ANTfrastructure moves to the commit where the riscv64 module scan sees the vector baseline, so the riscv64 build
  gets past its first module again.

### Added (2026-12-25, licences of the C and C++ runtime in the Linux packages)

- The Linux packages list the glibc and the GCC runtime that they bring for older hosts in
  `runtime/THIRD-PARTY-NOTICES.txt` beside the other licences: version, licence text and the source of that version.
- A library that has no licence there stops the package, and `check-deb-layout.sh` refuses it.
- The Apache text of Dear ImGui's fonts comes from the hub too, byte for byte the same.

### Fixed (2026-12-25, `Test-AllConfigs.ps1` ends with its builds' result)

- After a passing Linux TSan build it ended with exit 1, because the build's output counted as failed steps. The hub's
  `Invoke-SweepStep` now returns its result alone (ANTfrastructure pin).
- The hub's container runner sets `KATAGLYPHIS_IN_CONTAINER` in every run, so the script no longer does.

### Fixed (2026-12-26, the Windows debug build)

- `meshRangeSliceSuite` compiles with clang-cl again: it builds its span directly instead of through `subspan`.

### Changed (2026-12-25, the web demo's site has one build)

- **OxidANT's `webgpu-demo-site.sh` builds the whole site of the WebGPU demo**, and OxidANT's browser check opens the same
  one. The docs build made it a second time, without `--locked`, so nothing had tested what it published.
- The module is published after `wasm-opt -Oz`, so a visitor downloads less. Its 12 MiB limit moved to OxidANT and weighs
  that published file: `wasm-size-budget.sh` and `Test-WasmSizeBudget.ps1` are gone.
- The demo is published whole or not at all. Without the Colosseum or the sky, or with a module over the limit, the docs
  appear without the demo and the run ends red. Such a module stopped the whole site before.
- `Resources/assets.lock` no longer names `Colosseum-web`, which only the demo used. OxidANT's
  `resources/scenes/scenes.lock` pins it.

### Added (2026-12-25, "Sample glowing surfaces")

- **The path tracer aims at lamps and other glowing surfaces**, which a bounce finds only by chance. The picture is the same
  with less noise, by hardware rays and by the compute BVH. PATH TRACING has the switch "Sample glowing surfaces", on by
  default and saved with the user's defaults. Without a glowing surface nothing changes.
- OxidANT weighs and draws the triangles for both renderers ([Path Tracing](docs/source/path-tracing.md#light-from-glowing-surfaces)).
- The pin brings the WebGPU renderer's traced shadows and ambient occlusion on the deferred path.

### Fixed (2026-12-25, relief that was upside down)

- **A normal map on a model without tangents of its own no longer has its relief upside down**, glTF and OBJ alike: OxidANT's
  loader now takes the bitangent up the picture, as glTF has it. A stretched highlight's turn goes the right way round too.

### Added (2026-12-25, a scene with many lights)

- **LanternMarket**, a night market under 193 short-range lights, comes from AssetANT with every configure. It shows the
  lighting by screen tiles; `GoldenRender.TheLanternMarketsTilesShadeAsEveryLight` compares it with the loop over all lights.

### Fixed (2026-12-25, "Sample the sky" is kept)

- PATH TRACING's "Sample the sky" is saved with the user's defaults, and undo takes it back. The file handed the WebGPU
  editor's value on instead.

### Added (2026-12-25, levels of detail)

- **The Renderer tab's new switch "LEVELS OF DETAIL" draws far meshes with fewer triangles**, down to a sixteenth, where
  that changes less than a pixel. It works with shared meshes, occlusion culling, MSAA and the wireframe view. Shadows
  and ray tracing keep every triangle. It is off by default until it is measured.
- A scene gets its levels as it loads, so load it again after switching this on. The load then takes longer, and the
  meshes take about twice the memory.
- OxidANT makes the levels and picks them, for both renderers ([Levels of detail](docs/source/levels-of-detail.md)).

### Changed (2026-12-25, a switch that never switched)

- `third_party/CMakeLists.txt` no longer asks for `myproject_DISABLE_EXCEPTIONS`, an option this project never had. Google
  Benchmark is built as before.

### Removed (2026-12-25, the placeholder licence text)

- `LICENSE.rtf` held one sentence and no licence, and nothing read it. The MSI makes its RTF from `LICENSE`.

### Removed (2026-12-25, a library without a user)

- Microsoft GSL is no longer fetched, linked or shipped with its licence. No source here includes one of its headers.

### Fixed (2026-12-25, IWYU reads every file again)

- The nightly's IWYU report reads the units that include `vulkan.hpp`. Since the header is a Clang module, its older clang
  stopped at the module file, and 20 of 82 units went ungraded (run 51704710091). It reads the header as text now.

### Added (2026-12-25, light from the bright parts of the sky in the path tracer)

- **A window of light in a photo sky and the glow around a low sun no longer make the path-traced picture noisy.** Every
  surface asks the bright parts of the sky for light now, as in the Rust renderer. The mean stays the same.
- "Sample the sky" in the Renderer tab's PATH TRACING section switches it, on by default. An even sky, the white furnace and
  paths of one segment look exactly as before.
- OxidANT builds the table (`sky_table.rs`) and shares its shader. It works with ray-tracing hardware and without
  ([Path tracing](docs/source/path-tracing.md#light-from-the-bright-parts-of-the-sky)).

### Added (2026-12-25, glass in the traced modes)

- **The ray tracer and the path tracer show what lies behind a transparent surface.** Until now both drew glTF `BLEND`
  as solid. The ray tracer lays up to eight such surfaces over each other, and the path tracer's mean comes to the same
  picture. The sky and the fog behind glass are the ones raster shows.
- Transparent surfaces still cast a full shadow in every mode, traced shadows and AO included.
- OxidANT's `blend_chance.slang` holds the rule for both renderers ([Path tracing](docs/source/path-tracing.md#glass)).

### Added (2026-12-25, your own defaults and undo)

- **"Save as my defaults" in the View menu keeps the settings for the next start**, with the docks and the UI's scale;
  "Forget my defaults" removes them. Nothing is saved by itself. The Rust viewer reads and writes the same
  `kataglyphis/preferences.json`, and a setting only one of the two has stays in it. `--no-preferences` starts without
  the file ([Your own defaults and undo](docs/source/getting_started.md#your-own-defaults-and-undo)).
- **Ctrl+Z and Ctrl+Y take a change of the settings or of the model's place back and make it again**, as in the Rust
  editor and with its code. The new Edit menu does the same. A drag is one step.
- A flag may be written with dashes, as the Rust viewer's are: `--no-preferences` is `--no_preferences`.

### Changed (2026-12-25, traced textures as sharp as their rays)

- **The ray tracer and the path tracer read a texture at the level its ray is wide, not always at the finest one.** A far
  floor no longer sparkles, a path-traced picture settles sooner, and near textures stay as sharp as raster shows them.
- At a render scale below 1 with temporal AA the ray tracer now keeps the textures' detail as raster does.
- The width comes from OxidANT's `ray_cone.slang`, which both renderers share ([Path tracing](docs/source/path-tracing.md)).

### Added (2026-12-25, debug lines over the scene)

- **The Renderer tab's DEBUG section has four new switches that draw lines over the picture**: the boxes of the scene and
  its meshes, the ranges of the point and spot lights, the shadow cascades' boxes and the culling frustum. A line behind
  the scene is fainter. All are off by default, and then cost nothing. The ray-traced and path-traced modes show them too.
- The culling frustum stays where the camera was when its switch went on, and it still culls. So one can fly out and look
  at what it leaves out.
- OxidANT's `debug_lines.rs` collects the lines for both renderers ([Debug views](docs/source/debug-views.md)).

### Changed (2026-12-25, one name for a scene)

- **Both renderers name a scene by its folder and its file**, for example `Sponza/Sponza`, in the editor's title and for
  the file of its saved views. Before, they differed for a model directly in `Models/`, one nested deeper and one outside
  the library. The views of such a scene need their file renamed: `views/plane.json` is now `views/models-plane.json`.

### Added (2026-12-25, occlusion culling for each place of a mesh)

- **A wall hides the places of a shared mesh one by one.** Until now the CPU drew such a mesh, with all its places in view.
  Each place is a draw of its own now, over one copy of the geometry. A mesh with more than 1024 places stays with the CPU.

### Added (2026-12-25, occlusion culling with MSAA)

- **"Occlusion" works with MSAA too.** A mesh that shows in one of a pixel's four samples is drawn, and the picture stays
  as it is without culling. SSAO's prepass skips what is hidden as well: it culls by its one sample a pixel, and the
  forward pass by its four.

### Added (2026-12-24, traced modes without ray-tracing hardware)

- **Ray tracing and path tracing now also run on a GPU without ray tracing.** The rays then walk a hierarchy built on the
  CPU, in compute shaders. OxidANT builds and walks it, as for the WebGPU renderer. A GPU with ray tracing keeps its hardware.
- Cut-outs, moved models and playing clips work the same way. The GPU needs non-uniform texture indexing and buffer
  device addresses; the Raspberry Pi 5 has neither the first nor the texture slots, so it stays on raster.
- `KATAGLYPHIS_FORCE_COMPUTE_BVH=1` takes the compute way on any GPU that can. Three goldens draw one scene
  both ways.

### Fixed (2026-12-24, animated models)

- An animated model whose upload finds no staging memory now stands still. Before, it could read a buffer nobody wrote.

### Fixed (2026-12-25, a restart on one of two identical cards)

- **"Use" in the adapter list finds the card you picked, also when the driver has changed its order.** Two
  identical cards are still `#1` and `#2` in the list. Use, and a restart, now name the card by its PCI bus id, as in
  `--adapter "NVIDIA GeForce RTX 4090 (Vulkan) [0000:41:00.0]"`. Old names with `#2` still work, and so does the bus id alone.
- If the named card is gone, an identical one takes its place, with a warning in the log. Before, the choice was automatic.
- The rows and the choice are OxidANT's `kataglyphis_render_core::adapter_list` now, through the bridge's `adapters`.
  `AdapterChoices.ixx` no longer holds a copy of the rule.

### Changed (2026-12-25, MSAA below a render scale of 1)

- **With MSAA and temporal anti-aliasing a smaller scene gets smooth edges at the output's size.** Where an edge runs
  between a pixel's four samples, the mean reads each at its own place. Before, it read their average, which spreads an
  edge over a larger pixel. OxidANT's `temporal.slang` does it for both renderers.

### Added (2026-12-25, the white furnace under the Sun)

- A golden checks that the Sun sends no light into the path tracer's white furnace. The furnace goldens had it off, so
  they would have passed with it.

### Changed (2026-12-25, cut-out textures in the distance)

- **Leaves, grass and fences no longer thin out or vanish with distance.** OxidANT scales the mips of a MASK material's
  texture until as much of each passes the cut as of the full image. A texture that an opaque material uses as well is
  then held twice.

### Added (2026-12-24, occlusion culling)

- **The raster modes can skip meshes that nearer surfaces hide.** The Renderer tab's new "Occlusion" is off by default.
  The GPU draws what the last frame showed, makes a depth pyramid of it, and then draws what the pyramid does not hide.
  Nothing is missing for a frame when the camera turns ([Occlusion culling](docs/source/occlusion-culling.md)).
- The meshes are drawn by indirect calls, one for neighbours of the same cull mode. A device without indirect draws keeps
  the CPU's path. Transparent meshes and those a clip poses stay there too. The scene's geometry is in memory twice while
  the switch is on. What the device has no memory for the CPU draws.

### Added (2026-12-24, traced shadows and AO in the deferred path)

- **The deferred path can find the sun's shadow and the ambient occlusion by rays.** SHADOWS has a new row "Shadows" (Maps
  or Traced), POST the rows "AO" (GTAO or Traced) and "Rays". Both are off by default and need hardware ray tracing. The
  editor greys them where they cannot work and says why.
- A pixel casts one ray for each a frame. The frames before and the path tracer's filter steady them, for 56 bytes a pixel.
  Shadows are as soft as the sun's size and the caster's distance make them. MASK cut-outs, instances and posed meshes
  cast. Glass, fog, point and spot lights keep their shadow maps.
- [How it works](docs/source/traced-occlusion.md). Only llvmpipe has run it so far, no real GPU.

### Changed (2026-12-24, one material buffer a model)

- **A model's materials are uploaded once** instead of once per mesh. A model of 400 meshes and 40 materials keeps 9 KB
  of them instead of 3.6 MB.

### Added (2026-12-24, one mesh with many places)

- **A mesh that several nodes use is stored, built and drawn once**, and `EXT_mesh_gpu_instancing` loads. It has one set
  of buffers and one BLAS. The raster paths and the shadow maps draw its visible places in one instanced draw, two when
  some are mirrored. The TLAS names the BLAS once per place. Skinned meshes and those a clip moves stay copies.
- The editor's Visibility tab shows the number of draws. It still counts each place as a mesh.
- **Fixed: a mesh stretched along one axis shades right between its vertices.** Its normals are normalized at each
  vertex now, in all four modes.

### Added (2026-12-24, material shaders for the Raspberry Pi 5)

- **The forward and deferred paths can run on a device that cannot index a texture array**, or has no room for 128
  textures in one stage, as the Raspberry Pi 5. Each draw then binds its own six textures
  (`*_draw_textures.slang`). No map is dropped: 15 of 16 images are in use, and the log says so. Ray and path tracing
  are off there. A run on a real Pi 5 is still to come.
- `KATAGLYPHIS_FORCE_V3DV_LIMITS=1` makes any device count as one with the Pi's features and limits. On llvmpipe the
  frames equal the default ones byte for byte.
- No shader needs `shaderInt64` any more: buffer addresses are typed pointers. The engine no longer enables it.

### Added (2026-12-24, MSAA on the forward path)

- **The forward path can take four samples a pixel.** ANTI-ALIASING's new "MSAA" row turns it on; it is off by default, so
  every picture stays as it was. Edges of opaque, masked and glass surfaces against each other and the sky come out
  smooth, and a pixel that a surface half covers still shows the cloud behind it. The Rust renderer always takes four.
- The samples' light and depth, and OxidANT's `depth_resolve.slang` over them, exist only while forward draws with MSAA. A
  frame without clouds and temporal anti-aliasing skips that shader. A device without four samples stays at one and says
  so in the log.

### Added (2026-12-24, small engine work)

- The docs said a stored ETC2 or ASTC KTX2 is refused. It loads since OxidANT decodes both, and a test now shows it for
  five formats.
- **GPU-assisted validation now sees a read one past a mesh's last material.** A Debug build leaves a gap behind every
  allocation. Before, such a read fell in the next buffer and only a golden's pixels could show it. The gap is 257 bytes:
  at 256, VMA kept some free ranges apart for good and aborted at the end as if memory had leaked.
- **The chip in the scene's corner shows a load in flight**, as OxidANT's does: the scene's name, the stage and a moving
  bar. Both it and the status bar now say `uploading` before the upload, which a load waits two frames for.
- **A RenderDoc or Nsight capture names the editor's own objects too** (`imgui vertices`, `imgui texture`), and a mesh's
  buffers by their mesh (`mesh vertices 3`). Before, every mesh shared four names.
- **A new render scale no longer stalls the GPU**, nor does a switch between raster, ray tracing and path tracing. Auto
  scale took a full stop at each step. The old targets now wait for the frames that read them, so for those few frames
  both sizes hold memory. The switch between forward and deferred still waits, to never hold both.
- **Ray tracing holds 16 bytes a pixel less**: the path tracer's history exists only while path tracing draws. A look at
  the ray-traced mode and back starts the mean over, as one at the raster mode did.
- **Clouds at full resolution hold 2 bytes a pixel less**: the half-resolution target exists only while they march at half.
- **Without SSAO and contact shadows, and in the traced modes, 4 bytes a pixel less**: SSAO's two pictures go with it.

### Added (2026-12-24, debug views, the wireframe and GPU memory)

- **The Renderer tab's new DEBUG section shows one value of the surfaces in place of the lit picture**: base colour,
  normal, roughness, metallic, emission, occlusion, dielectric reflectance, depth or shadow cascades. The values are as
  stored, so a pixel can be read off: 128 is a roughness of 0.5. Both raster paths show the same codes.
- **"Wireframe" draws every edge over grey faces.** Blended surfaces such as glass keep their edges and lose their faces, so
  what lies behind them shows. The edges are made when the view is first picked.
- A traced mode rasters while a view is on, and the editor says so. Off brings back the picture and its adapted exposure.
- **The profiler's new Memory tab shows what the renderer holds on the GPU**, and the card's budget where the driver has
  `VK_EXT_memory_budget`.
- OxidANT's `debug_view.slang` and `debug_view.rs` hold the views, their texts and the edges for both renderers. The
  frame uniform grew by one `float4` (`debugView`).

### Added (2026-12-24, saved views and flights)

- **The Camera tab saves views of a scene and flies through them.** A view holds the camera, the sun's direction and the
  render mode. "Fly through" moves smoothly from view to view until the last one, "Stop" or a hand on the camera.
- Each scene's views are in `views/<scene>.json` below the working directory. The Rust viewer reads the same files:
  OxidANT's `view_book.rs` and `flight.rs` do the work for both.
- `--view FILE#NAME` starts the engine at a saved view. A view that cannot be read ends the start with the reason.
- `compare-renderer-pixels.sh --view` and `Compare-RendererPixels.ps1 -View` compare the two renderers from a saved view.

### Added (2026-12-24, scene tools)

- **A click on the picture picks a part of the model.** A box marks it, and three arrows and three rings on it move and
  turn the whole model, about the world's axes. A click beside the model takes them away again.
- OxidANT finds the part and holds the handles for both renderers (`GltfModel::picker`, `scene_tools.rs`). Here
  `ModelPicker` keeps the one, and `gui/SceneTools` draws the other in ImGui.

### Added (2026-12-24, clearcoat, sheen and anisotropy)

- **Car paint, cloth and brushed metal look as their glTF files say**, in all four modes: `KHR_materials_clearcoat`,
  `KHR_materials_sheen` and `KHR_materials_anisotropy`. The numbers of the extensions are read, their textures are not.
  OxidANT's `layered_brdf.slang` shades them for both renderers. A material without them looks as before.
- The G-buffer has no room for the layers, so deferred draws a mesh that has them a second time after the lighting pass.
  Other meshes cost nothing more there.

### Added (2026-12-24, moving to another adapter without a restart)

- **The Renderer tab's Use moves the picture to another adapter while the program runs.** The scene, the camera, the
  clip's time and every setting stay. An adapter that refuses leaves the old one drawing, and the status bar says why.
  Only when neither adapter draws does the program restart, as every Use did before. The Rust viewer still restarts.
- `RendererHost` owns the renderer and replaces it as a whole. The scene's files are read once more for the new device.
  The move is tested on one adapter only; a host with two is still to be tried (BACKLOG).
- **A lost device no longer ends the program at once.** The renderer is built again on the same adapter, and the scene comes
  back. A second loss within 600 frames, or a device that cannot be built, ends the run as a failure, as before.

### Added (2026-12-24, HDR output)

- **The engine shows highlights brighter than white on an HDR display.** POST has a new "HDR" switch, off by default, with
  "Paper white" and "Peak" in nits. It is greyed where the surface offers no linear scRGB or Windows' HDR mode is off. Up
  to half of white the picture is the SDR one; above that it runs up to the display's peak. Screenshots stay SDR.
- The curve and the last pass are OxidANT's `hdr_display.slang` and `hdr_present.slang`. Nobody has seen it on an HDR
  display yet: a golden checks the numbers in a sixteen-bit target.

### Added (2026-12-24, a denoiser for the path tracer)

- **PATH TRACING's new "Denoise" cleans up a young path-traced picture** (off by default). It filters along the surfaces
  and, while the camera moves, keeps what the last view found. A grown mean passes nearly unchanged. OxidANT's
  `denoise.slang` does it for both renderers.

### Added (2026-12-24, temporal upscaling)

- **A render scale below 1 with temporal anti-aliasing now fills the output's own pixels over the frames.** Before, the
  mean was as small as the scene and post stretched it. Auto scale profits as well, and changing the scale keeps the
  mean. OxidANT's `temporal.slang` weighs the samples and its `mip_bias` keeps the textures as fine as the output.

### Added (2026-12-24, sky visibility)

- **Courtyards, arcades and rooms no longer glow in the raster and ray-traced modes.** The sky and the sunlit ground lit
  every surface as if nothing stood around it. OxidANT now bakes a grid per scene, off the render thread, of how much
  sky, ground and lit surface each place sees, and the ambient light is scaled by it. The Sky tab's "Occluded" turns it off.
- The bake crosses the bridge (`SkyVisibility.hpp`). A scene of several models gets no grid and looks as before.

### Fixed (2026-12-24, swapchain message)

- A swapchain that a resize made out of date is logged as information, no longer as an error, so a GPU test that counts
  errors does not fail by it.

### Added (2026-12-24, colour tables)

- **A `.cube` file grades the picture**: `KATAGLYPHIS_COLOR_LUT` names it, and POST's new "Grade" mixes it in. Post
  looks each tonemapped, display-encoded colour up in it, before the dither. OxidANT's `color_lut.slang` and its `.cube`
  reader do the work, so both renderers show one grade.

### Added (2026-12-24, the air before a distant scene)

- **What stands far away fades into the computed sky**, in every render mode. The Sky tab's new "Distance" says how many
  kilometres of air the scene's size stands for. 0, the default, leaves every picture as it was. The far ground pales,
  turns blue, glows towards the sun and reddens as the sun sinks. The air is OxidANT's (`Atmosphere::far_air`).

### Fixed (2026-12-24, the Windows build compiles its shaders again)

- The Windows lane compiles Slang with the release the Linux image pins (ANTfrastructure pin). It took the Vulkan SDK's older
  `slangc`, which refused this project's shaders (run 51454032512).
- Clang compiles `vulkan.hpp` once, as a header module (`Src/VulkanHeaderModule`). As text it counted anew in each of 49
  modules, and the units that import the renderer ran out of clang-cl's 2 GB of source locations (run 51508797544).

### Changed (2026-12-25, one source for the shared headers and the gates' switches)

- The six C++ headers this project copied from ANTfrastructure are gone. The engine, its suites and the fuzz suite include
  them from the submodule (`kataglyphis_native_headers`). Seven tests of those headers went with them: the hub now runs
  its own on Linux and Windows.
- A restart on another adapter and a dropped file use the same headers for the program's path and for UTF-8 names.
- The lint gates' switches stand once, in `quality-report.toml`. CI, the hooks and a run by hand read them there.

### Fixed (2026-12-25, folders with any name on Windows)

- **The program starts for an account whose folder name the system's code page cannot hold.** The log file opened by its
  narrow name, before the crash handler was in place, so the program ended without a message. spdlog now opens its files by
  their wide names.
- Shaders, fonts and `--check_resources` work in such a folder too: the file readers and `resolveSpirvPath` take the path
  itself.
- Every path in the log, the editor and the startup notice is UTF-8 from `utf8_path.hpp`. An umlaut in a model's name
  showed as a broken character. A row in `quality-report.toml` refuses `path::string()` in `Src/`.

### Fixed (2026-12-25, a crash while saving the pipeline cache)

- **The pipeline cache is saved through a temporary file that is renamed**, as the sky's baked light already was. A crash
  or a second instance could leave half a file. Both caches use one helper, `Src/shared/util/CacheFile.hpp`.
- A saved pipeline cache over 256 MiB is damaged, so the start warns and begins with an empty one instead of reading it.

### Fixed (2026-12-25, a Linux Debug build can go without the address sanitizer)

- **`myproject_ENABLE_SANITIZER_ADDRESS` counts for the engine too.** Its `CMakeLists.txt` set `-fsanitize=address` by hand
  and never read the option. Only the hub's sanitizer module sets the flag now, and a row in `quality-report.toml` refuses
  one in the build files.

### Changed (2026-12-25, less build code of our own)

- The top `CMakeLists.txt` alone pins the Windows runtime of every target. `third_party/CMakeLists.txt` pinned Abseil's a
  second time, to the same value.
- Windows targets no longer all get `NOMINMAX`. Only FuzzTest needed it, and the hub sets it there. A source that includes
  `windows.h` defines it itself.
- The ClangCL presets no longer name coverage: it is off unless a preset turns it on.
- `.github/actionlint.yaml` and `.github/FUNDING.yml` are gone. The hub's linter brings the runner labels, and GitHub takes
  the funding links from the account's `.github` repository.

### Changed (2026-12-25, the licence page names no commits)

- `docs/source/LICENSES-README.md` named old commits of eight submodules and old versions of nine crates. It names the place
  that holds each pin now. Its log of pin moves is in git.
- Every licence was read again at the pinned commits. New on the page are FuzzTest's BSD-3-Clause notice for its generated
  parser, the parts of other projects in nlohmann/json, and all direct crates of the bridge and the renderer.

### Added (2026-12-24, specular anti-aliasing)

- **Highlights no longer sparkle on small or distant round and bumpy surfaces** in the forward and the deferred path. The
  roughness rises with the normals a pixel spans, by OxidANT's `specular_aa.slang`. Flat surfaces look as before.

### Changed (2026-12-24, one look with the family)

- **The editor wears the kataglyphis-theme**: the brand's dark greens and square corners, as on the slides, the websites
  and in the apps. Only status dots, drawn icons and the colour picker's cursor stay round. Disabled text is brighter.
- `KataglyphisImGuiStyle.ixx` names the brand's roles and mixes the steps between them, the same bytes as in OxidANT's
  editor. A test holds the roles to `brand.css`, so a new brand colour fails until the editor follows.
- The website's WebGPU demo wears it too, its page and its editor, by the OxidANT pin. The README shows a new picture.
- The pin also brings the demo a Distance in the Sky tab, the kilometres of air before the scene.

### Added (2026-12-24, contact shadows)

- **Contact shadows**, off by default: SHADOWS has "Contact", how far off a caster may stand. A short walk over the depth
  towards the sun darkens what the shadow maps' texels are too coarse for, in both raster paths. The walk is OxidANT's
  `contact_shadow.slang`. SSAO's pass runs it and shares its blur, so its two targets are RGBA16F now.

### Added (2026-12-24, glTF's index of refraction and specular)

- **`KHR_materials_ior` and `KHR_materials_specular`** in all four shading paths: glass, plastic and varnish reflect as
  strongly, and in the tint, their file says. Every dielectric reflected a plain 4 % before, which stays the default.
  OxidANT reads both extensions. Their textures are not read yet.
- The G-buffer has a fourth target, RGBA8 (28 bytes a pixel with its depth). `ObjMaterial` is 224 bytes.

### Fixed (2026-12-24, joints that mirror)

- **A joint that a clip mirrors no longer turns its part of the skin inside out**, in every render mode. While only some
  of a skin's joints mirror, raster draws both sides and the normals say which one shows.

### Added (2026-12-24, depth of field in the path tracer)

- **The path tracer has a lens.** PATH TRACING's "Lens radius" and "Focus distance" blur what lies off the focus. 0, the
  default, is the pinhole of before.

### Added (2026-12-24, reference pictures from the path tracer)

- **A path-traced picture can end.** "Stop at" ends the mean at that many samples a pixel. The picture stays, and only a
  copy of it is drawn from then on. 0, the default, goes on for ever.
- **A firefly clamp**, off by default: a sample brighter than the limit keeps its colour and drops to it.
- **"Save as .hdr"** writes the scene's light before exposure and tonemap, in every mode, beside F12's screenshots. The
  encoder and the sample count are OxidANT's, over the bridge's new `reference.rs`.

### Added (2026-12-24, temporal anti-aliasing follows what moves by itself)

- **A mesh that moves keeps smooth edges** under temporal anti-aliasing, whether its model's transform moves it or a clip
  does. `MotionPass` draws how far each such mesh went since the last resolved frame, and OxidANT's resolve reads its
  history from there. Until now it relied on the clip of its history alone. A still scene draws nothing more.
- The pose pass keeps each posed vertex's last position, 12 bytes a vertex of a rig.

### Changed (2026-12-23, the weekly riscv64 GPU run has room for the new tests)

- Eight raster shards instead of four. The slowest had come to 5 h 02 of the job's 6 h (run 50427400883), and by its
  times the new goldens would have taken it past them. The occlusion corner has a shard of its own.

### Added (2026-12-23, posed vertices under GPU-assisted validation)

- The Sunday job that checks raw buffer addresses on the device also draws the animated scene. The pose pass reads four
  buffers and writes the vertices through such addresses, and none of the job's eight tests ran it.

### Fixed (2026-12-23, an editor test could lose its click)

- `ImGuiInputDriver` keeps the display's own events from the window it drives. The GPU tests share one display, so a window that
  another test opened could take the pointer between a hover and its press. `AQualityPresetPressSetsItsKnobsAndAnEditIsCustom`
  failed that way once.

### Added (2026-12-23, light off the ground under a photo sky)

- **A photo sky stands over a sunlit ground**, as the computed one does, in every mode: albedo 0.3 under the scene's
  Sun, scaled by Ambient like the sky. Undersides were nearly black, since a photo's own ground is dark. The rule is
  OxidANT's, so both renderers light a scene alike.
- `SceneUBO` holds the ground's light (`skyGround`), 640 bytes in all.

### Changed (2026-12-23, pull requests build with GCC)

- A pull request and a push to `develop` also run the `gcc` job: the GCC build, its CPU tests and coverage. #136 broke
  only that build, and its pull request was green. The job runs beside `clang-tests` and is the shorter of the two.

### Fixed (2026-12-23, the GCC build with the shared test headers)

- The GCC header units ignore the include folder `Test/shared`. Only the test targets have it, so the tests built a second
  set of units, and GCC refused to mix it with the engine's ("CRC mismatch").

### Fixed (2026-12-23, the riscv64 build finds the C++ standard module)

- With the new CI image, CMake stopped at its first compiler check: `Cannot find source file: .../bits/std.cc`. The
  map of the standard library's modules pointed nowhere. The ANTfrastructure pin moves to the commit that repairs it.

### Fixed (2026-12-23, the shaders compile with slangc 2026.23.1)

- OxidANT moves to `6de150f3`. The CI image of 23 December brings slangc 2026.23.1, which refused `forward.slang`, so
  every Linux build failed. The new pin declares the depth textures the way that compiler asks for.

### Fixed (2026-12-23, a wall beside a tall cloud loses its sky)

- The same pin brings the corrected cloud light. The raster and ray-traced ambient sums the cloud box's faces a point
  sees. A wall beside a tall box kept up to 0.42 too much of the sky's light.

### Added (2026-12-23, a test for the analysis script)

- `test-static-analysis-format.sh` runs `run-static-analysis-format.sh` over the hub's stand-in tools. It fails when
  clang-format, clang-tidy or IWYU reads the wrong folders, or scan-build another target or the build's own tree. The
  script had no test, and its scan-build step graded nothing for months.

### Changed (2026-12-23, the Doxygen settings come from the hub)

- `Doxyfile.in` names only this project's own settings, 8 lines instead of 2,891. The rest comes from the hub's
  `Doxyfile.base`, which AccelerANTgine uses too. The API pages and all 1,034 graphs stay the same.
- A formatter had once broken the old file's first 150 lines, and it named a source folder that is gone. Doxygen printed 28
  warnings for that; now it prints none.
- A debug build no longer runs Doxygen. The docs job does, or `cmake --build <tree> --target doc_doxygen`.

### Changed (2026-12-23, the finished Linux packages are checked by the hub)

- The hub's hardening gate now also reads the program in the tarball and the AppImage. Before, the lane unpacked only the
  .deb for it.
- The hub installs and starts the finished Flatpak, which replaces our own code for that. The Flatpak must carry every
  license text of the .deb it wraps; only the project's own license was checked before.

### Changed (2026-12-23, one run for all script suites)

- The lint workflow and the push hook run every suite in `scripts/linux/tests` through the hub's shared runner, and a
  new suite needs no entry anywhere. Before, a job of its own named eight of the nine. `test-gpu-timing-export.sh` ran
  only in the nightly mutation lane, and the push hook ran none.
- The two test suites that switch the working directory share one guard, `ScopedWorkingDirectory.hpp`.

### Changed (2026-12-23, environment variables and test files come from the hub)

- The engine and the suites read and set environment variables through the hub's `shared/native/environment.hpp`, which
  replaces `common/EnvironmentVariable.hpp`, three setters and one class here. The sync-validation tests now give the
  caller's own layer settings back instead of clearing them.
- Every test file and folder has a name of its own and goes with its test, through the hub's
  `shared/native/temp_files.hpp`. About 30 tests used fixed names, so two runs on one host shared them, and a failed
  assertion left the files behind.
- The test that every lane script refuses a host run starts each script now, through the hub's
  `t_assert_container_only`. Before, it searched them for the call.

### Changed (2026-12-22, every Windows package is checked for every license text)

- The build reads the finished ZIP, MSI and setup too and wants each of the bundle's roughly 260 license texts in them. Until
  now only the MSIX was checked, for 21 texts. The comparison is ANTfrastructure's; this repository only compares the
  bundle with the texts' sources, now including each crate's license.

### Changed (2026-12-22, CI installs every Windows installer through the hub)

- The Windows lanes install the MSI, the MSIX and the setup `.exe` on a runner without the build image and start the
  engine from each. Before, no lane installed the MSIX, the x64 setup or the arm64 MSI. The hub's shared check replaces
  45 lines here.
- The MSIX check reads all licence texts in one call instead of starting Python for each of the 21.

### Changed (2026-12-22, build policy and analysis gates come from the hub)

- `cmake/ProjectOptions.cmake` calls the hub's `myproject_set_exceptions` and `myproject_require_cpp_modules`, and the
  hub names the clang-cl Debug runtime with and without ASan. What compiles stays the same in every Linux preset.
- `kataglyphis_add_test_suites` picks the test suites of each build type, so the suites' own build-type checks are gone,
  and with them `WINDOWS_CI`, which nothing read. `LogPolicy.hpp` takes the spdlog mapping from the hub's `log_level.hpp`.
- `scripts/linux/run-static-analysis-format.sh` runs the hub's whole gates and is 200 lines shorter. Its `RUN_*`
  variables and the two `clang-analyze-html` options are gone.

### Fixed (2026-12-22, the Linux static analysis analyses again)

- scan-build builds the program in a fresh tree of its own. It ran over the tree the job had just built, so it compiled
  no file of `Src` and reported "No bugs found". The first real run analysed 231 units, 150 of them the renderer's own,
  and found no bug. The step stays advisory.
- The second analyzer step is gone. It ran `clang++ --analyze` without the build's flags and stopped at a missing header
  in 59 of 65 files; `continue-on-error` hid it.

### Fixed (2026-12-22, `Test-AllConfigs.ps1` starts its container builds)

- The sweep passed `-Configurations` and its value on as plain words, so the container build took them for its own first
  parameters and stopped at `-Isolation`. It now passes them by name.

### Added (2026-12-22, glTF animation)

- **The Vulkan engine plays a glTF's clips**: node transforms, skins, morph targets and lights, in forward, deferred, ray
  traced and path traced. It showed the file's first pose only. OxidANT's Rust keeps the clock and samples the pose, the
  code the WebGPU renderer plays; one compute pass moves the vertices, and a traced frame updates the moved meshes' BLAS
  in place ([Animation](docs/source/animation.md)).
- The Model tab's ANIMATION section lists the clips, starts the one pressed, holds the pose and sets the time and the speed.
  A loaded scene starts its first clip.
- The timing panel and `KATAGLYPHIS_GPU_TIMING_JSON` have the `Pose` pass.

### Changed (2026-12-22, ground-truth ambient occlusion)

- **SSAO is ground-truth ambient occlusion**, OxidANT's `gtao.slang`, in both renderers. A corner darkens as rays cast
  from it find, a flat surface keeps all its light at any angle, and the occlusion stops at the silhouette in front of
  it. The floor is dark deep under a car, too ([Post-processing](docs/source/post-processing.md)).
- The Renderer tab has an SSAO radius, 0.1 to 5 scene units, 0.6 as before.
- `SsaoStage`'s two half-size targets are RG16F: the occlusion and the nearness of its surface, 1.5 B/px more.
- `GoldenRender.SsaoLeavesACornerTheLightThatRaysFind` compares each corner pixel with 576 cast rays.

### Added (2026-12-22, a sun with a size)

- **Shadows soften with the distance to what casts them**, in forward, deferred, ray traced and path traced, through the
  same OxidANT shaders as the WebGPU renderer's. The Sun tab's Size is the sun's diameter in degrees: 0.53 by default,
  the real one, up to 10; 0 gives the hard sun as before.
- The cascades search for blockers and fill a disk as wide as their penumbra (`soft_shadow.slang`). The PCF radius is now
  the least an edge is softened. The ray-traced mode sends 5 shadow rays at the sun instead of 1, and 11 more where they
  disagree; the path tracer aims each at a random point of the disk (`sun_disk.slang`).
- The Sun tab's Soft edges switch leaves the size out of the shadow maps' filter, which then reads them (2r+1)² times a
  pixel instead of 24 to 56 times. The Low and Medium presets switch it off; traced rays always go by the size.
- `GoldenRender.AShadowsEdgeSpreadsOverTheSunsDiskInEveryMode` compares each mode's penumbra with its closed form.

### Added (2026-12-22, a sky computed from the air)

- **A third sky beside the photo and the navy: a clear day's, after Hillaire (2020).** The Sky tab's Sky row picks it and
  Haze sets the dust and water in the air (0 to 10 times a clear day's). It follows the Sun: blue at noon, red at the
  horizon, dark once it has set. The air dims and reddens the Sun's own light too. Forward, deferred, ray traced and path
  traced draw it, mirrors show it, and it lights the scene and the clouds. The photo sky stays the default.
- OxidANT's Rust computes it for both renderers (`kataglyphis_render_core::atmosphere`): one table of 64 by 96 texels, baked
  again only when the haze, the Sun's height or its light change. The `sky_bake` stage uploads it and bakes the maps that
  light the scene into the same frame, so a moved sun waits for nothing.
- `GoldenRender.EveryModeDrawsTheComputedSkyAndTheSunInIt` and three more hold the drawn sky, a mirror's, a white wall's
  light and the Sun's own to what the Rust side computes.

### Added (2026-12-22, temporal anti-aliasing)

- **An edge shows each side's exact share of its pixels.** The Renderer tab's Temporal AA averages the last frames, each
  sampled at another place in its pixels: 64 while the picture stands still, 10 while the camera moves. Forward, deferred
  and ray traced; the path tracer keeps its own mean. It runs in FXAA's place, off by default and on in the Ultra preset
  ([Post-processing](docs/source/post-processing.md)).
- OxidANT's Rust decides each frame's sample, the reprojection and the weight for both renderers
  (`kataglyphis_render_core::temporal`), and one shader resolves in both (`taa.slang`).
- F12 averages 16 frames of its own under it, so a shot is as smooth as the screen, whose mean goes on after it.
- The new `temporal` stage has its own row in the timing panel and in `KATAGLYPHIS_GPU_TIMING_JSON` (`Temporal`).
- `GoldenRender.TemporalAaReachesAnEdgesExactCoverageInEveryMode` and five more hold still, panned and moved edges to
  their exact coverage.

### Added (2026-12-22, height fog)

- **Fog lies over the scene's bottom, and the sun's shafts stand in it**, in forward, deferred, ray traced and path traced.
  The Sky tab's FOG section sets its density, its height and how much brighter it is towards the sun, all measured in
  the scene's own size. It is off by default ([Height fog](docs/source/fog.md)).
- OxidANT computes it for both renderers (`fog.slang`, `kataglyphis_render_core::fog`): the air along a ray has a closed
  form, and a volume of 160 by 96 by 64 texels holds how much of it the sun reaches past the cascades and the clouds. The
  path tracer finds the shafts with its own rays.
- The new `fog_volume` stage has its own row in the timing panel and in `KATAGLYPHIS_GPU_TIMING_JSON` (`FogVolume`).
- `GoldenRender.UnshadowedFogHasItsClosedFormInEveryMode` and four more hold it to the summed air, to the path tracer's
  shafts and to its place while a clip plays.
- The clouds' and the fog's storage textures come from one helper (`StorageTexture.ixx`).

### Fixed (2026-12-22, compute reads of the scene's uniforms)

- **Without hardware ray tracing the shared set's uniforms were not visible to compute**, though the clouds' passes read
  them on every device. Their bindings name the compute stage always now.

### Fixed (2026-12-22, files that animate through an extension)

- A glTF with an animation channel that targets no node loads, as `KHR_animation_pointer` writes them. OxidANT's reader
  drops that channel with a warning; it refused the whole file.

### Fixed (2026-12-22, path-traced shots)

- **F12 saved one noisy frame while the screen showed a path-traced mean of hundreds.** A shot now takes as many samples a
  pixel as the screen's mean holds, in at most 64 frames, and the screen's mean goes on after it. Size and frame count
  come from OxidANT (`kataglyphis_render_core::shot`), so both renderers save the same picture; the engine's copy of the
  size and the source scan that compared it are gone. `GoldenRender.APathTracedShotHasTheScreensSamples` counts the
  pixels an edge blends in the PNG.

### Changed (2026-12-22, reversed depth)

- **The camera's depth runs from 1 on the near plane to 0 on the far one**, in both renderers at once, since a float is
  finest near 0, where the projection crowds the distance. It ran from 0 to 1. The projection is OxidANT's
  (`render_core::lens`), and the shaders and `common/SceneDepth.hpp` take both ends from one file, `scene_depth.slang`.
- **The deferred path no longer draws stripes over lit faces.** It rebuilds each position from the depth, and between the
  planes a loaded scene is framed with the old depth missed by more than the shadows' bias
  (`GoldenRender.DeferredLightsAFramedSceneAsForwardDoes`).
- Two surfaces 4 m apart at the far end of an 8 km scene keep their order. They had the same depth, so the last one drawn
  covered the other (`GoldenRender.ANearerSurfaceFarAwayIsNoTie`).
- Shadow maps keep 0 at the light.

### Fixed (2026-12-22, the photo sky's light follows the sun)

- Moving the sun turns the photo sky, but the light and reflections baked from it kept the direction the sun had at load.
  The bake now keeps the photo's own frame and the lookups turn with the sun, in every mode and without a new bake
  (`GoldenRender.TheSkysLightTurnsWithTheSunInEveryMode`). Cached bakes of the old layout are ignored.

### Changed (2026-12-22, one click from the docs into the Colosseum)

- The README, the start page and `webgpu_demo.md` show the demo's picture, and a click opens the demo with the Colosseum
  on screen. The page no longer embeds a second, 800 px wide demo.
- `docs/source/_static/css/beschleunigerballett.css` is gone: the family theme has a dark start page of its own.
- `images/webgpu-editor.webp` is a new shot in full resolution: the whole Colosseum, path traced in Chrome.

### Changed (2026-12-22, the Windows Pester job is the hub's lane)

- `windows-x64.yml`'s `pester-tests` job calls ANTfrastructure's `cmake-product-pester.yml` instead of its own 36 lines.
  It runs the same checks: this repo's suites, the formatter wiring, and the hub's generated-artifacts and CMake presets
  suites. They now run at the hub's `PESTER_VERSION` instead of a copied 6.2.0.

### Changed (2026-12-22, the container wrapper is the hub's template)

- `scripts/linux/run-in-container.sh` is ANTfrastructure's `run-in-container-sh` template, declared in
  `.antfrastructure-shared.manifest` so the shared-config check compares it. Only the `RUN_IN_CONTAINER_ARGS` line is
  this repository's: root, `/tmp/home`, and the `bb-build`, `bb-cargo` and `bb-sccache` volumes, as before.
- `submodule-pins.yml` stops pinning Pester 6.2.0; the hub's workflow reads `PESTER_VERSION` from its `versions.env`.
- The hub pin moves to `f9ab5df`, the first commit with the template and that default.

### Fixed (2026-12-22, the WebDAV parameters are back)

- `Build-Windows.ps1` takes `-WebDavHostname`, `-WebDavUsername`, `-WebDavPassword`, `-RemoteBasePath` and
  `-LocalAssetsFolder` again. A given value becomes the variable the hub's driver reads (`WEBDAV_HOSTNAME`,
  `WEBDAV_USERNAME`, `WEBDAV_PASSWORD`, `REMOTE_BASE_PATH`, `WEBDAV_LOCAL_BASE_PATH`) for that run only, and it beats
  a value already set. CI keeps passing the variables, so no password reaches a command line there.
- `BuildWindowsWebDav.Tests.ps1` runs the wrapper over a stub driver.
- The 2026-12-21 entry said `-SkipBuild` stopped packing. Nothing changed there: the old script cleared its
  configurations before the package step, so it packed nothing either. That line is gone.

### Added (2026-12-22, better shared lighting for both renderers)

- The clouds dim the ambient and IBL light under them in every mode, not the sun alone: `scene_cloud_ambient` in the
  raster and ray-traced passes, `scene_cloud_sky` in the path tracer, both over OxidANT's `cloud_shadow.slang`.
  `GoldenRender.CloudsDimTheSkysLightUnderThemInEveryMode` holds all four modes to one share.
- Shadow cascades fade into each other over the last tenth of a slice, through OxidANT's `cascaded_visibility`.
- `compare-renderer-pixels.sh --mode forward|deferred|raytraced|pathtraced` compares both renderers in any mode, and the
  verdict now counts differing pixels and writes `difference.png`; until now it compared the means alone. On Dinosaurs
  (lavapipe, aarch64) at most 0.01 % of the pixels differ by over 24 levels in any of the four modes.

### Changed (2026-12-22, more of the frame from Rust)

- The path tracer samples with OxidANT's Owen-scrambled Sobol sequence and picks punctual lights by their contribution.
- The projection, the viewport remap and its sanitizing, the Model tab's transform and the clouds' drift are OxidANT's,
  called once a frame through `oxidant_bridge/frame_math.h` (`FrameMath.cpp`). The C++ copies are gone, and with them the
  two parity tests that compared them; `RendererParity.LensMatchesOxidantsWithRowOneNegated` stays.

### Changed

- The CI-image guard `require_container_run` is ANTfrastructure's `linux/scripts/lib/container-guard.sh`;
  this repository's copy is gone. The hub pin moves to `8077d38`, the first commit that has it.

### Added (2026-12-22, a Flatpak beside the .deb)

- Linux releases carry a Flatpak beside the `.deb` and the AppImage, for x86_64 and aarch64. It wraps the `.deb`, so
  it starts through the same launcher, and CI installs it and runs `--version` and `--check_resources`.

### Changed (2026-12-21, the Windows build is the hub's driver)

- `Build-Windows.ps1` hands its steps to ANTfrastructure's `Invoke-CmakeProductBuild.ps1`, which reads
  `Build-Windows.config.psd1`. The Slang precompile, the staged validation layer with its WGSL and the MSIX license
  check stay here as hooks in `scripts/windows/modules/Ballett.BuildHooks.psm1`. The hub moves to `ae4146f`.
- The WebDAV credentials come only from `WEBDAV_HOSTNAME`, `WEBDAV_USERNAME`, `WEBDAV_PASSWORD` and `REMOTE_BASE_PATH`;
  the `-WebDav*` and `-RemoteBasePath` parameters are gone, and so is `-LocalAssetsFolder`.
- The arm64 ASan suite's `tests.json` entry names `debug_crt`, so the hub's runner finds the debug CRT itself.

### Fixed (2026-12-21, every test suite carries the crash handler)

- The hub moves to `6f73a5c`, whose `kataglyphis_add_crash_dump` reads the handler's path at call time. Each
  `Test/*` directory includes `CommonTestBuild.cmake`, and the guard skipped the module's include after the first, so
  the later suites, the Debug `compileTestSuite` among them, built on Windows without a handler and left no dump.

### Changed (2026-12-21, the fetched dependencies are pinned in the hub)

- Abseil, googletest, GSL and Corrosion come from the hub's `cmake/FamilyDependencies.cmake`. googletest is now its release
  archive, whose digest GitHub publishes. The hub moves to `3c88216`.
- The arm64 run job takes the hub's pinned Vulkan loader (`vulkan-loader: true`, 1.4.363.0) instead of its own 1.4.357.0 download.

### Changed (2026-12-21, the CMake presets come from the hub)

- `CMakePresets.json` inherits ANTfrastructure's hidden base presets; every other resolved value stays the same. Renamed
  with the hub's spelling: the test preset `default` is `test-linux-debug-clang`, and `x64-ClangCL-Windows-RelWithDebInfo`
  builds in `build-clangcl-relwithdebinfo/`.
- The hub's `CMakePresets.Integrity.Tests.ps1` replaces this repo's own suite.

### Fixed (2026-12-21, the Windows Release build gets its extra CMake arguments)

- A comment line after a backtick ended the `Invoke-ConfiguredBuild` call in `Build-Windows.ps1`, so `-ConfigureExtraArgs` ran
  as its own command and every Windows lane with a Release build failed. The comment moves above the call.

### Changed (2026-12-21, coverage flags are set once)

- The flags come from the hub's `Tests.cmake` through `myproject_options`. The second, tree-wide block in `CMakeLists.txt`
  goes, so the dependencies are no longer instrumented. The clang report shrinks to `Test/compile/compileSuite.cpp`: it runs
  `compileTestSuite` only, and never held a file from `Src/`.

### Changed (2026-12-21, googletest is hash-checked)

- `third_party/CMakeLists.txt` gives googletest's archive a `URL_HASH`, the one AccelerANTgine checks. Renovate does not
  move a hashed archive, so a bump moves the URL and the hash together by hand.

### Changed (2026-12-21, the Windows lane can keep a compiler cache, and keeps none yet)

- `Build-Windows.ps1` restores and saves the sccache directory when CI passes one. `windows-x64.yml` passes none: a local
  debug build stored 1.9 GB, 1.7 GB of it C++20 module files, and the lane builds three configurations. The first cap,
  1000 MB, would have evicted the build's own entries, and the repository's other caches already pass GitHub's 10 GB.

### Changed

- **The shader-sharing page is a short one.** The catalogue of shared Slang modules moves to `shader-modules.md`, its sentences split; `shader-sharing.md` keeps the pipeline, the target tables and the material table. The retired naga route's history is left to git.
- **The model-loading page is a short one.** `model-loading.md` keeps the loader, the material fields and the texture budget; `model-formats.md` has the OBJ and glTF readers, `async-model-loading.md` the parse/upload split and multi-mesh files.
- **The GPU test pages are short ones.** `gpu-golden-testing.md` runs the suites, `golden-tests-writing.md` helps to write a
  test, and `gpu-validation.md` covers synchronization validation and device loss. `cpp-renderer-improvements.md` is now the
  steps for changing the renderer; its table of finished work stays in the git history.

### Changed (2026-12-17, the fuzz suite comes from the hub)

- The five fuzz executables become one `fuzzTestSuite`, built by ANTfrastructure's
  `cmake/KataglyphisFuzzTest.cmake` as in AccelerANTgine, and registered with ctest: the ASan lane runs
  its tests through ctest instead of a loop, and the Windows lanes start the one executable. The abseil
  force-include and the Windows ASan helpers go; abseil and FuzzTest build with the tree's ASan. The module
  fails the configure when `ABSL_TAG` is below FuzzTest's `absl_TAG`.
  `KATAGLYPHIS_RELEASE_COMMIT_TESTS` and `RELEASE_FUZZ_TESTS` become `KATAGLYPHIS_RELEASE_TESTS`, which
  also builds the fuzz suite in the Windows arm64 cross Release tree. The riscv64 Debug tree, which has no
  sanitizer, now builds the fuzz suite too and runs its seeds under QEMU in unit mode.
- New `fuzz.yml`: coverage-guided fuzzing (`linux-fuzz-clang`) of every fuzz target on Tuesdays and
  Fridays and by hand, from a corpus kept in the Actions cache, through the hub's reusable lane.
  `release.yml` waits for it, so a finding stops the release.
- Two build-integrity tests that matched the per-target fuzz lists give way to two that check the
  Windows runners start the fuzz suite and that no Linux ctest exclude drops a fuzz test.
- `scripts/linux/ci-image-ref.sh` goes with the fuzz-seed loop, its last caller.

### Fixed (2026-12-17)

- `MyTestSuite.IntegerAdditionCommutes` overflowed `int` on large inputs; UBSan stops it under ctest, so it
  adds in 64 bits.
- FuzzTest moves from `704efb3` (`release_2026-06-29`) to `9a8a033` on `main`, which `.gitmodules` now
  tracks; the Renovate App had followed the release line back. The release reads an empty
  `std::vector<uint8_t>` corpus entry past its buffer, which stopped both byte-vector targets on their first
  coverage-guided run; upstream fixed it in `39e5d58`.

## [1.8.0] - 2026-12-16

### Added

- The README shows the newest release in its Release row, by the
  [family's versioning rule](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/versioning.md).
- `images/webgpu-editor.webp`: the browser demo's editor with the Colosseum scene (by Sulo456, CC BY 4.0), the preview
  jonasheinle.de shows for this project.

### Changed

- **CI runs in the family's three tiers.** A PR and a push to `develop` run the gates, the script suites and
  `clang-tests` with the format check. The new `nightly.yml` (01:47 UTC, only when `develop` moved) runs the other
  five Linux x64 jobs, the clean-host package check, the docs publish, the mutation gates, the code quality report
  and Windows x64. `release.yml` still runs every lane. `codeql.yml` replaces GitHub's default CodeQL setup: Sundays
  and every push to `main`, `actions` and `c-cpp`.
- `on-request.yml` has a group per run that never cancels, so each lane's own group still decides which request wins.
- **The docs site has the family's one structure.** The hub writes the start page and the sidebar from the README's
  documentation table, so `docs/source/index.rst` is gone. The include graph page comes from the hub as well; the local `graphviz_generator.py` is gone, and so are three
  pages that only said their text had moved to OxidANT.
- Local container runs get both sccache levels: the hub pin (9984316c) brings `run-in-ci-image.sh`'s defaults, so
  `scripts/linux/run-in-container.sh` gains the S3 level from the host's key file, and `RUSTC_WRAPPER` and
  `KATAGLYPHIS_IN_CONTAINER=1` come from the runner. The wrapper keeps `bb-sccache`, so every checkout shares one
  disk level. `compile-slang-shaders.sh`, `run-lint-gates.sh` and `compare-renderer-pixels.sh` now refuse a host
  run too, and `test-require-container-run.sh` checks that every guarded entry point calls the guard.
- The four clang compiler caches (debug, asan, tsan, profile) are capped at `SCCACHE_CACHE_SIZE=2200M` (was 1200M).
  A clang debug build needs about 1.65 GiB, so at 1200M each run evicted its own first entries and the next run hit
  nothing: 0 of 584 in CI. In the CI image, a second uncapped build hit 574 of 586 and took 183 s instead of 1072 s.
  Over the 10 GiB quota GitHub evicts the oldest caches first, mostly those of pull-request branches.
- `powershell-quality.yml`, `python-static.yml`, `renovate-entrypoint.yml` and `security-audit.yml` cancel a branch's run when a newer push supersedes it, as `lint-gates.yml` already did; `develop` and `main` keep every run.
- Forward and deferred shade the punctual lights their 16-pixel tile lists instead of every light. The renderer
  bins once a frame with OxidANT's `render_core::tile_grid` through the cxx bridge's `light_tiles` module, after
  the frame's rescale, and the lighting reads the grid through OxidANT's shared `light_tiles.slang`. A tile with more
  than 32 lights, and a frame without a grid, shade every light, so the tiled frame equals the all-lights loop
  (`GoldenRender.TiledPunctualLightsMatchEveryLightInForward`, `...InDeferred`).
  `BM_BridgeTileLightBin/{0,2,256}` times the bin at the goldens' 1200x768.
- The shadow-cascade fit runs in OxidANT's `render_core::cascades`, which the C++ engine calls once a frame through the
  cxx bridge's `cascades` module, with no allocation. The fit's near plane reaches the nearest caster of the scene's
  box, so a caster in front of a cascade casts its shadow on a device without depth clamp. Each cascade's bias scale
  reaches the shadow shader in the scene UBO's `cascadeBiasScales`. The C++ fit and its tight-fit path are gone.
- The skybox faces decode once for both renderers, in OxidANT's `assets` crate. `SkyBox` and the cloud golden load
  them through the bridge's `skybox` module, so stb no longer decodes the skybox. The cloud ambient's cube average
  and the switched-off sky's navy come from OxidANT's `render_core` too, so the ACES inverse and the navy constant
  leave C++. `BuildIntegrity.CloudAmbientNavyIsTheDisabledSkyDisplay` holds the Rust navy to `drawn_sky.slang`.
- The path tracer traces a frame in one dispatch when every sample of every pixel fits the segment budget
  (4,194,304 segments); a bigger frame still splits into tiles. The C++ planner and the Rust renderer's `plan()`
  decide alike, so a 1200x768 frame at one sample and two bounces is one dispatch in both.
- The Cargo licence bundle's stager command comes from the hub's `cmake/CargoLicenseStager.cmake`
  (`kataglyphis_cargo_license_command`). `cmake/CargoLicenses.cmake` keeps its forbidden packages and its budget.
- Every Windows target defines `NOMINMAX`: FuzzTest at its 9a8a0332 pin includes `windows.h` before its `std::min`
  calls, and clang-cl rejected the expanded `min` macro.
- `KATAGLYPHIS_LOG_LEVEL` sets the log level for a run. The policy is the hub's `shared/native/log_level.hpp`
  (asset `log-level-native`), which AccelerANTgine shares; `app/LogPolicy.hpp` maps it to spdlog. Without the
  variable nothing changes: a release build logs warnings, a debug build everything, the console info and above.
- The file reader's guards (Windows device names, regular files only, an `exists` that cannot throw) and its
  byte read are the hub's `shared/native/file_read.hpp` (asset `file-read-native`), which AccelerANTgine
  shares; `FileReader.ixx` keeps their names and its line-by-line text read.
- The hub pin brings its fixed clang-cl test `PATH`: `kataglyphis_register_gtest_target` no longer collapses
  `PATH` to the suite's own folder.
- The UTF-8 path conversions (`utf8PathText`, `utf8PathBytes`, `narrowPath`) are the hub's
  `shared/native/utf8_path.hpp` (asset `utf8-path-native`), which AccelerANTgine shares; `Utf8Path.ixx` keeps
  their names.
- The install-path lookup is the hub's `shared/native/install_paths.hpp` (asset `install-paths-native`), which
  AccelerANTgine shares. `Src/shared/util/InstallPaths.hpp` keeps this project's app name and the `Resources`
  marker. `test-install-paths.sh` and its six mutations moved to the hub.
- The README's CI-lanes and tooling highlights merge, so it has six, as the family's README rule asks.
- `AGENTS.md` follows the family template's six numbered sections, as every other code repository's
  does: what the project is, what the hub owns, submodule pins, pitfalls, build-run-test, docs. The
  content is unchanged; former top-level sections are subsections, so their anchors still resolve.
  `lint-gates.yml` and `scripts/linux/run-lint-gates.sh` turn on the hub's `agents-drift` gate.
- `FrameCapture::copyFinished` had no caller, so it is gone (BACKLOG P3).
- The tracer's camera miss returns the drawn sky, not `sky_with_sun`, which the sky pass drew over anyway (BACKLOG P3,
  OxidANT pin `3f938d2`).
- GNU builds import the big headers as GCC header units. The hub's launcher (ANTfrastructure PR #710) builds the headers
  listed in `cmake/header-units.json.in` once per flag set and points each module compile at them. A test unit that imports
  the renderer peaks at about 2.4 GB instead of 5.7 GB and compiles in about 13 s with the header units built (40-65 s before).

### Removed

- The agentic-loop wrappers (`scripts/agentic-loop/`) and the five `.opencode/commands/` files. The coding harnesses (Claude Code, opencode) run the loop now; ANTfrastructure keeps its drivers.

### Fixed

- The deferred path covers a depth tie with the same surface as the forward path. Its G-buffer pass tested Less,
  so the first coplanar draw won there and the last one on the forward path. It tests LessEqual now, as both forward
  pipelines do (`GoldenRender.DeferredAndForwardPickTheSameCoplanarSurface`).
- SSAO no longer changes which surface the forward pass draws. Over SSAO's prepass the forward pass tests the
  prepass's depth with another pipeline: a depth tie went to the last draw there and to the first without SSAO, and
  lavapipe could compute the two pipelines' depths an ulp apart, so the Windows lavapipe lane saw
  `GoldenRender.SsaoDarkensTheAmbientLightAndNeverTheDirectLight` change a Sun-only frame. `shader-manifest.json`
  sets the hub's new `spirvInvariantPosition`, so every vertex shader's `Position` is decorated `Invariant` after
  Slang, which cannot emit it, and `BuildIntegrity.EveryVertexShaderPositionIsInvariant` checks the binaries. The
  forward pass tests LessEqual over its own depth too, so a tie goes to the last draw with and without SSAO
  (`GoldenRender.SsaoKeepsTheForwardPassesPickBetweenCoplanarSurfaces`).
- A failed `FrameSync::create` no longer leaves a run that never draws again (BACKLOG, owner 2026-12-05). It takes
  the pointer overloads of `createSemaphore` and `createFence`, which return the failure where the enhanced ones
  asserted, and returns it. The renderer tries it three times (`createWithRetries`), then ends the run as a lost
  device. Tests: three `FrameSyncUnit` cases.
- Every load starts at its start view, as Rust reframes every load (BACKLOG, owner 2026-12-05). An unframed scene
  after an unframed one kept the flown camera and set its orbit ahead at the new scene's depth; it now returns to
  the fixed pose. `startPose` and `lastLoadFramed` are gone. Test: `SceneFramingUnit.EveryLoadStartsAtTheFramingOrTheFixedPose`.
  The golden harness pins its view as the fixed pose (`Camera::set_fixed_pose`) and waits for the startup scene
  before a test places the camera, since the landing load now reframes it.
- Pinch and two-finger pan are recorded as won't-do (owner 2026-12-05): GLFW reports no touch events.
- `GUI::cleanUp` destroys the ImGui context even when no device is left, so a later test's ImGui init no longer fails
  with `Already initialized a platform backend` (BACKLOG P2, RX 9070 XT run of 2026-12-01).
- `SceneConfig` resolves a model through `resolveResourceRelativePath`, not the working directory, so a run from the
  repo root finds it (BACKLOG P2).
- A streak of dropped frames ends the run. A frame whose command buffer fails to reset, begin or end, or whose uniform
  update or recording fails, is dropped and recreates the swapchain, so out of memory that never passed looped on that
  forever. After 60 drops in a row, with no frame drawn between, the run ends as a fatal frame error (BACKLOG P3).
  Test: `Integration.ADroppedFrameStreakEndsTheRunAtTheLimitAndADrawnFrameStartsItOver`.
- GCC 16.2 no longer crashes on the defaulted `operator==` of `AdapterChoice` in an exported module: the comparison is
  explicit now. VMA's implementation compiles in its own target, so its macros stay out of the header units.

### Added

- The clouds shadow the sun in every mode. A compute stage bakes their optical depth along the sun into a shared
  map every frame the wind blows, and otherwise only when the clouds or the sun change; raster scales its cascade visibility by it, RT and both path tracers
  their sun light. The CLOUDS section's Cloud shadows switch (on by default) turns it off; the wind does not
  restart the path tracer's mean.

- `KATAGLYPHIS_IBL_CACHE_DIR` names a folder in which the IBL bake keeps its maps, so the GPU tests' processes of one
  run share one bake instead of drawing it each: a riscv64 raster shard baked the same sky 44 times at 53-127 s each.
  The file's key holds every input of the bake (the faces' hash, the yaw, the SPIR-V's hash, the device, the maps'
  sizes and formats); a truncated, corrupt or mismatched file is logged and ignored, and a write is a rename of a
  finished temporary file. `run-ctest.sh --virtual-display`, the riscv64 GPU shards and `Invoke-LavapipeTests.ps1`
  give each run a folder; unset, nothing changes. Tests: `AmbientBakeCacheUnit.*` and
  `Integration.ACachedIblBakeLoadsTheBytesTheBakeDrew`.
- The photo sky turns about up so its sun sits under the light's azimuth, on by default in both renderers (plan X19;
  OxidANT pin `58950be0`). OxidANT's `render_core::photo_sun` finds the photo's sun once per load and gives the yaw;
  the sky pass, the path tracer's camera miss and the IBL bake read the cube turned, so `sun_mask.slang` still masks
  the drawn sun. The bake runs at load and keeps that load's azimuth. The cloud composite's cube average does not
  depend on the turn. Test: `GoldenRender.ThePhotoSunIsDrawnWhereTheLightIs`, the twin of OxidANT's
  `the_photo_sun_is_drawn_where_the_light_is`.
- The C++ editor spins a bounds-framed scene until the first drag, as Rust does (BACKLOG). A load turns the spin on
  when `autoOrbit(framing)` says so, Rust's `Framing::auto_orbit`. `Camera::advance_auto_orbit` then turns 30 degrees
  a second about the orbit's target. A drag, a look or a fly key ends it, as do path tracing and Frame the scene;
  the wheel does not. Only `App::run` advances it, so goldens never spin. Tests: two `OrbitCameraUnit` cases and
  `SceneFramingUnit.OnlyABoundsFitSpins`.
- The four post goldens are timed under QEMU (BACKLOG): 282-615 s each in run 47463511555, against a median
  of about 360 s for the raster tests around them. They need no shard of their own. `docs/source/ci.md` records
  the times.
- `run-cargo-tests.sh` forwards its arguments to the hub's `cargo_test.sh`, and the Linux lane passes `--no-fail-fast`
  (BACKLOG). Before, one crashed test binary hid every binary after it. `buildIntegrityGpuLaneSuite` checks the
  forwarding.
- A frame whose command buffer fails to end reports it (BACKLOG P3). Under `VULKAN_HPP_NO_EXCEPTIONS`
  vulkan.hpp's enhanced `end()`, `reset()`, `waitIdle()`, `getFenceStatus()`, four-argument
  `acquireNextImageKHR()` and `setDebugUtilsObjectNameEXT(info)` assert on a failure, so the renderer's checks
  after them never ran: a swapchain out of date at acquire or a lost device in an idle wait aborted a Debug
  build. They now take `common/ResultReturningCalls.hpp` or the pointer overload. A frame whose reset, begin or
  end fails, out of memory, is dropped and the next one draws; a screenshot's drops its copy, and a single-use
  buffer that never ended is freed, not submitted. `ScopedDispatchFault.hpp` fails the calls through the
  dispatcher in six `Integration` tests and one `ObjectNamesUnit` test; the screenshot's reset and the frame's two
  ends on its abort paths have no fault test.
  `BuildIntegrity.CheckedVulkanCallsTakeTheOverloadThatReturnsTheirResult` fails their enhanced spellings and
  those of `begin`, `submit2`, `submit`, `waitSemaphores`, `waitForFences`, `resetFences` and `presentKHR`,
  knowing a command buffer by its declaration or by the `vk::Result` its call's result meets.
- Both renderers credit a scene alike, before a load too (BACKLOG P3, OxidANT pin `1f9c2ac`). A library row's
  tooltip names the scene's credit between its path and the double-click, as OxidANT's does: a glTF's
  `asset.copyright`, else the `ATTRIBUTION.txt` beside the model, through the bridge's `model_credit`, read once per
  row at its first hover (`modelCredit`, `sceneConfig::libraryRowTooltip`). The Rust renderer's library,
  status bar and About fell back to no `ATTRIBUTION.txt`, so its OBJ scenes went uncredited; they now take
  `kataglyphis_assets::scene_meta::file_credit` and `credit`, as the engine's loader does.
  `Integration.ALibraryRowsTooltipShowsTheCreditBeforeALoad` hovers a row and measures the three-line tooltip.
- Two identical adapters stay apart, and a relaunch keeps a `--` (BACKLOG P3). Both renderers number the entries that
  repeat another one, `... (Vulkan) #1` and `#2` in the order listed (`distinguishAdapterEntries`, OxidANT's
  `entry_labels`), so a relaunch on the second twin no longer restarts on the first, and a request that is a whole
  entry picks that device before a better-ranked one whose label contains it. OxidANT's `relaunch_args` puts `--adapter` before a
  `--`, as `relaunchArguments` does, and its viewer reads the scene past one.
- The Rust path tracer seeds each sample from its index in the mean (BACKLOG P3): `traced.slang` seeded a dispatch
  from its first sample and continued that stream, so the chunk size changed which samples a pixel drew. OxidANT's
  `path_tracing_splits_a_frame_without_changing_its_mean` is the twin of
  `GoldenRender.PathTracingSplitsAFrameWithoutChangingItsMean`.

### Added

- The editor orbits and zooms as the Rust one does (BACKLOG P3, plan C9; OxidANT pin `3631fa4`). A left drag over the
  scene turns the camera about its target at 0.25 degrees per logical point, and the wheel takes a tenth of the
  distance off per notch within the scene's radius range, both `kataglyphis_render_core::orbit_controls` through
  the bridge's new `camera.rs`. The target lies ahead at the depth of the scene's centre (`framing::orbit_reach`),
  set at every load and Frame the scene, and flying carries it along. One table, `KeyBindings.ixx`, is what the
  CONTROLS list draws and what every handler of its keys, buttons and wheel reads; the list gains Left drag and
  Wheel. `BuildIntegrity.TheKeyTableIsTheRustEditors` holds it to Rust's `KEY_BINDINGS` row for row, and
  `OnlyTheKeyTableNamesABoundKey` and `EveryControlInTheKeyTableHasAHandler` hold the handlers to it.
  `Integration.ALeftDragOrbitsTheTargetAndTheWheelZoomsTowardIt` drives the drag and the wheel through the window's
  callbacks.
- A GPU timing budget for the post chain, and the adapted EV in the editor (BACKLOG P3).
  `Test/perf/baselines/gpu-timing-budgets.json` holds workloads now: `frame`, as before, and `post-chain`,
  `GoldenRender.RendersNonBlankFrameThroughThePostChain`'s frame with auto exposure on and bloom, SSAO and the dither
  at their defaults; `Test-GpuTimingBudget.ps1 -Workload post-chain` runs and checks it. The POST panel's **Adapted**
  row shows the auto exposure's EV, which each reduce copies into its image's readback and the renderer reads after
  that image's fence (`GoldenRender.EditorShowsTheAdaptedExposure`).
- A failed load and the load in flight on the status bar's notice line, as Rust's `notice_text` shows them (BACKLOG
  ideas, OxidANT pin `4681734`). A library pick or a drop that does not load leaves `Could not load <name>: <error>`
  in red until the next load starts; a dropped file that is no model says so the same way. While a load runs, its
  `Loading <name>  ·  parsing` line takes the bar, muted, ahead of any notice. Both texts are OxidANT's
  `render_core::load_notice`, through the bridge's `load_progress_text` and `load_failed_text`.
- Rust's Frame the scene and its startup notice line (BACKLOG P3). The Camera tab's **Frame the scene** button and
  View > Frame scene put the camera back at the loaded scene's start view, the bridge's framing or the fixed pose,
  with its field of view and fly speed, as Rust's `FrameScene` does. The status bar shows the startup's notes in
  amber until the next load starts, Rust's `Notice::Hint`: a command-line model that does not exist, a
  `KATAGLYPHIS_MODEL_OVERRIDE` that names no file, or Rust's fetch hint when the default scene is not fetched.
- The C++ editor starts at the quality preset Rust's native viewer starts at on the same adapter class (BACKLOG P3,
  OxidANT pin `d9dec5f`): High on every class, llvmpipe's CPU included, as `quality::for_adapter` decides outside a
  browser. The bridge's new `native_startup_preset` hands the C++ app that decision, so a change to Rust's native
  policy reaches both editors; `App::run` applies and logs it, the golden harness keeps its own settings. Tests:
  `QualityPresetDrift.EveryAdapterClassStartsAtRustsNativePreset`,
  `BuildIntegrity.AppRunStartsAtTheAdaptersPresetAsRustsViewerDoes`.
- `KHR_meshopt_compression` (BACKLOG P3, OxidANT pin `fdfbe3f`): OxidANT's loader also reads gltfpack's `-cz` output,
  required or not, for both renderers and with no new crate: the attribute codec's version 1 (per-block control
  modes, 1-bit groups, per-channel byte, 16-bit and rotated 32-bit XOR deltas) and the COLOR filter (YCoCg-R, 8 or 16
  bits), as meshoptimizer's scalar decoder does. Each view is held to the extension it names, so an EXT view with a
  version 1 stream or a COLOR filter, a KHR one with an index codec version 0 stream, and a view under both still
  fail the load. `GoldenRender.MeshoptCompressedCubesDrawLikeTheirUncompressedOriginal` draws a third cube,
  `cube_meshopt_khr.glb`, and the round trip matches its corners with `cube.gltf`'s and
  `cube_colors_meshopt_khr.glb`'s colours with `cube_colors.gltf`'s within 1.5 steps of 1/255. The WebGPU demo's
  wasm grows by 4,274 bytes, to 11,089,296 of its 12 MiB budget (`wasm-size-budget.sh` in the image).
- The WebGPU demo on a phone, installable and offline (BACKLOG, owner requests; OxidANT pin `1ef3aa5`). Under 520 CSS
  pixels, or 480 high under a finger, the Rust editor folds its menus into one and opens its docks as sheets over the
  scene; a finger gets 44-point rows, two fingers pan, and a phone's three-times canvas starts with Auto render scale.
  The page takes `touch-action: none` and one header row on a phone. `scripts/linux/docs-build-web.sh` stages the demo
  through OxidANT's `webgpu-demo-stage.sh`: a web app manifest (standalone, OxidANT's logo at 192 and 512 px) and a
  service worker that precaches the page, the module and the wasm under the build's content hash, the sky, and the
  Colosseum once loaded, so a release never serves a cached build and the demo opens offline.
  The hash covers the Colosseum and the sky, which the build stages first, so a scene-only release replaces the
  cache too. `test-docs-build-web.sh` checks the one hash in the staged page and its worker. OxidANT's `web-browser.yml`
  checks the Colosseum, the manifest, the worker, an offline reload and a phone both ways up.

- Every object the engine creates on its Vulkan device carries a name in a capture (plan X8's remainder):
  `VulkanBuffer::create`, `VulkanImage::create`, `VulkanImageView::create`, `Texture`'s creation calls and
  `DescriptorSetGroup::create` take a name (`debug::ObjectName`, a literal or a literal with an index such as `global ubo 1`), which buffers and images also
  give their VMA allocation; acceleration structures (`blas N`, `tlas`), samplers, pipeline layouts, shader modules,
  command pools and buffers, fences, semaphores, query pools, queues, the swapchain and the pipeline cache are named
  where they are made, each pipeline layout once by its pass. The instance is named once the
  device exists; the surface and the debug messenger stay unnamed (llvmpipe allocates a name for a surface and never
  frees it, and it crashes naming the loader's messenger); ImGui's backend objects stay unnamed. Without
  `VK_EXT_debug_utils` a name costs one pointer test.
  `Integration.EveryObjectOfARenderedFrameCarriesAName` renders every mode and finds a named object of each kind, no
  pipeline layout named twice and no unnamed VMA allocation;
  `BuildIntegrity.EveryBufferCreationPassesAName` fails a buffer creation without a non-empty name.
- `BuildIntegrity.GgxEnergyIsEvaluatedOnceInEachLightingPass` pins the GGX energy fit to one call in each lighting
  shader, `deferred/deferred.slang`, `rasterizer/rasterizer.slang` and `raytracing/raytrace.rchit.slang`, three in
  all (BACKLOG P3).
- Rust's quality presets in the C++ Renderer tab (BACKLOG P3, OxidANT pin `67ae598`): a QUALITY row first, Low, Medium, High and Ultra over
  the knobs both renderers have (Low and Medium deferred with FXAA Always and Auto render scale at 0.75 and 1, Low
  without SSAO and bloom; 1024, 2048 or 4096 shadow texels, one to three cascades, PCF radius 1 to 3), and Custom,
  shown after an edit of one of those knobs and never picked. The table is OxidANT's: `QualityPreset` moved, with
  `RasterPath` and `FxaaMode`, into the wgpu-free `kataglyphis_render_core::quality`, and the bridge's new
  `quality.rs` hands the C++ editor each preset's knobs and the preset a set of knobs is at
  (`gui/QualityPreset.ixx`); C++'s Raster FXAA is Rust's Deferred only, since C++ forward has no MSAA. A preset
  keeps Auto's target and every other setting, and flags a shadow rebuild only when the map or the cascades change.
  Tests: `QualityPresetDrift.TheRowsAreRustsAndTheEditorsDefaultsAreHigh`, `QualityPresetUnit`,
  `Integration.AQualityPresetPressSetsItsKnobsAndAnEditIsCustom` and `BuildIntegrity.TheQualityRowIsTheRustEditors`.
- The editor chooses the adapter (BACKLOG P2, owner request), as the Rust editor does: the Renderer tab's ADAPTER
  section lists every Vulkan device with its type (discrete, integrated, virtual, CPU such as llvmpipe or lavapipe)
  and, for one the renderer cannot use, what it lacks (Vulkan 1.3, dynamicRendering, synchronization2, ...); Use
  restarts the program on another with the same arguments and `--adapter <entry>` (a failed start ends it with an error). `--adapter <name>` and
  `KATAGLYPHIS_ADAPTER=<name>` pick the usable device whose entry contains the name, ignoring case, a CPU device
  included, with Rust's matching (`vulkan_base/AdapterChoices.hpp`, held to OxidANT's `adapter.rs` by
  `BuildIntegrity.AdapterChoicesFollowRustsAdapterRs`); `--gpu` decides when no name is given or none matches. The
  status bar shows Rust's "Integrated GPU" hint while a usable discrete GPU is listed. Every device is logged with
  its type and reason. The WebGPU demo keeps its hint, since the browser picks the adapter.
- A tonemapper choice and dither in both renderers (plan N2, OxidANT pin `ee4d8a5`): OxidANT's new
  `common/tonemappers.slang` holds ACES, Khronos PBR Neutral and AgX behind `apply_tonemapper`, and `encode_display`,
  the sRGB encode with an 8x8 Bayer dither under half a code whose every aligned tile sums to zero. `post.slang` takes
  the pick and the dither from `PushConstantPost` (20 bytes), the Rust tonemap from its uniforms; each reads the
  exposure buffer as ACES did. The Renderer tab's POST section has Rust's Tonemapper (ACES by default, so no golden
  moved) and Dither (on) rows. The photo skybox stays ACES's inverse under every pick: the sky's radiance, its IBL
  bake and the traced misses do not depend on the display transform. The golden harness pins the dither off;
  `GoldenRender.EveryTonemapperRampsAGreyCardFromBlackToWhite` and `DitherBreaksAGradientsBandsAndKeepsItsMean`,
  the shared vector file `tonemappers.json` on the SPIR-V and two `GoldenMetrics` checks of the CPU twins cover it.
- Render scale with Rust's Auto controller (plan C6 step 2, OxidANT pin `98ca856`): the scene renders at 0.25 to 1
  of the output per side (default 1) and post filters it up, bilinearly below full scale, as the Rust tonemap does;
  post, FXAA, the editor, the frame capture and F12 stay at the output's size, and the HDR and bloom captures read
  the scene's targets. Every scene target and pass follows the scale, the clouds' too,
  the ray-tracing dispatch and bloom's and SSAO's half-resolution targets included, which still read the swapchain's
  extent before; a new scale resizes them as a swapchain recreation does, and the path tracer's mean starts over.
  OxidANT's `render_scale` moved into the bridge's `kataglyphis_render_core` with no new crate, so the extent rule,
  the editor's ranges and the `AutoScaler` exist once: the app steers the scale toward a target frame rate (default
  60 FPS, 20 to 144) from the GPU's pass times, else the median of the raw frame times, as Rust records them, on
  raster frames only. The Renderer tab has
  Rust's Render scale, Auto scale and Target rows, and the viewport chip shows the scene's size and percentage.
  `Integration.SceneTargetsFollowTheRenderScale` and `GoldenRender.HalfRenderScaleDrawsTheFullScalePictureInEveryMode`
  cover the targets, the modes, the restart and the picture.
- `EXT_meshopt_compression` (plan N4, OxidANT pin `354ea61`): OxidANT's loader decodes gltfpack's `-c` and `-cc`
  output for both renderers, in safe Rust and with no new crate (the bridge stays at 62 runtime packages): the
  attribute codec's version 0, the triangle and index codecs and the octahedral, quaternion and exponential filters,
  as meshoptimizer's scalar decoder does, whose MIT text the bridge's licences now carry. Each compressed view is
  decoded in place into its parent's range (of a fallback buffer, which is never read, a URI-less placeholder or a
  buffer with data) before an accessor reads it; before, a glTF requiring the extension failed to load. A broken
  layout or stream fails the load, one file's views decode to at most 1 GiB, and a placeholder may declare no more
  bytes than its views decode, each rounded up to 16.
  `GoldenRender.MeshoptCompressedCubesDrawLikeTheirUncompressedOriginal` draws gltfpack cubes, the codecs alone
  and with the filters, against `cube.gltf` from a corner, so three faces' normals count, and the round trip matches
  their corners with its. The WebGPU demo's wasm
  grows by 25 KB, to 11.0 MB of its 12 MiB budget.
- Exposure and auto exposure (plan C5, OxidANT pin with `common/exposure.slang`). Post scales the composited HDR
  radiance by `2^EV` before ACES, reading the EV from one two-float storage buffer, `[adapted EV, target EV]`, as the
  Rust renderer does; a manual EV (default 0, -4 to 4) writes it every frame, and auto exposure (default off, rate 3
  per second, 0.1 to 10) builds a 64-bin luminance histogram of the HDR target and adapts towards middle grey with
  OxidANT's `histogram.slang`, compiled to SPIR-V. Nothing is read back on the frame path. The Renderer tab's POST
  section holds the three settings, and `KATAGLYPHIS_GPU_TIMING_JSON` gains `Histogram` and `ExposureReduce`. At the
  default 0 EV no golden changed; `GoldenRender.ExposureScalesTheRadianceBeforeTheTonemap` and
  `GoldenRender.AutoExposureConvergesOnTheFramesLogAverageAndHolds` grade both against the frame's HDR capture.
- Bloom (plan C5, OxidANT's `bloom/bloom.slang` and its new `common/bloom_filter.slang`, compiled to SPIR-V): a
  half-resolution bright pass over the exposed, clouded HDR target keeps what lies past white, a separable 9-tap
  Gaussian spreads it four texels and keeps its energy, and post adds it times the strength before ACES. The default
  strength is the Rust renderer's 0.6 (0 to 2, the Renderer tab's Bloom row); 0 records no pass.
  `KATAGLYPHIS_GPU_TIMING_JSON` gains `Bloom`. The harness pins bloom at 0, so no golden changed;
  `GoldenRender.BloomSpreadsABrightCardsEnergyAndConservesIt` grades its energy, reach and composite.
- SSAO (plan C5, OxidANT's `ssao/ssao.slang`, compiled to SPIR-V): half-resolution depth-only occlusion and its 3x3
  blur, which darkens the ambient and IBL light only, never the direct light (the owner's rule for both renderers,
  so plan C11's AO rule is in). It reads a depth before the pass that lights the scene: the G-buffer's on the deferred
  path, a new single-sample depth prepass of the opaque and MASK meshes on the forward one; the lit shaders multiply
  OxidANT's `screen_space_occlusion` into their ambient term, a BLEND surface excepted. The default strength is the
  Rust renderer's 0.7 (0 to 1, the Renderer tab's SSAO row); 0 records neither pass. `KATAGLYPHIS_GPU_TIMING_JSON`
  gains `Ssao`, inside `Main`. The harness pins it at 0, so no golden changed;
  `GoldenRender.SsaoDarkensTheAmbientLightAndNeverTheDirectLight` proves the rule on both raster paths. On llvmpipe
  the forward prepass costs what the forward draw does (`Ssao` 491 ms against 4 on the deferred path).
- `Colosseum-ktx2` (AssetANT release `Colosseum-ktx2-v1`, CC BY 4.0) is in `Resources/assets.lock`, fetched with
  `KATAGLYPHIS_FETCH_ALL_ASSETS` for the model picker: `Colosseum-gltf` with its 69 textures as UASTC KTX2 through
  `KHR_texture_basisu`. On llvmpipe they upload as BC7, 190 MiB of device memory against 760 MiB, and `load_flat`
  peaks at 706-714 MiB against 1288-1298 MiB for `Colosseum-gltf`; five views of both render within 49-58 dB PSNR.
- WebP textures (`EXT_texture_webp`), lossy and lossless, alpha included (OxidANT pin `12ff01e`). OxidANT's loader
  decodes WebP for both renderers through `image`'s pure-Rust `webp` feature, prefers an `EXT_texture_webp` image
  over the core `source` (after a `KHR_texture_basisu` one) and falls back to the next image when it does not decode.
  Before, a glTF that required the extension failed to load, and one with a PNG fallback drew the PNG. The bridge's
  runtime graph grows from 60 to 62 packages on all five bridge targets (`image-webp`, `quick-error`), and
  `cmake/CargoLicenses.cmake`'s budget with it; both crates ship their own MIT and Apache-2.0 texts, which the hub's
  stager installs. `GoldenRender.WebpOnlyTextureDrawsItsRampInEveryMode` and
  `GoldenRender.WebpTextureDrawsInsteadOfItsPngFallback` draw OxidANT's 32x32 lossless ramp.
- GPU-assisted validation of the shaders' buffer-device-address reads (plan X6), which `robustBufferAccess` never
  covers. `linux-x64.yml`'s new `gpu-av` job runs Sundays and on a dispatch with `gpu-av`: the debug build, then the
  eight goldens of `scripts/linux/gpu-av-goldens.txt`, which read materials in every render mode, on llvmpipe with the
  layer's GPU-AV and its safe mode on; a read outside every buffer logs
  `VUID-RuntimeSpirv-PhysicalStorageBuffer64-11819`, which `run-ctest.sh --virtual-display`'s log scan fails. They
  took 607 s against 319 s without GPU-AV on 6 aarch64 cores. A planted far read past the materials in
  `fetch_material` was reported from the forward, deferred, ray-traced and path-traced shaders, and one in the any-hit
  shader from that stage; the clean tree reports none. A read one past a mesh's last material is not reported (GPU-AV
  checks only that a read falls in some buffer); the goldens' pixel assertions failed it instead.
  `Invoke-SyncValidation.ps1 -GpuAssisted` stages the same settings on a host GPU through the hub's new
  `Invoke-VulkanValidationRun -GpuAssisted` (ANTfrastructure pin). `BuildIntegrity.GpuAvJobRunsItsGoldenListWithGpuAvOn`
  holds the list to runnable goldens, since ctest ignores a line that names no test, and the job's ctest step to both
  settings and to a list path that resolves from its build directory, where ctest runs.
- Device-loss breadcrumbs and `VK_EXT_device_fault` (plan C10). A device loss now logs one block, once: for each
  swapchain image's last submitted frame, the last scope the GPU completed and the first it did not
  (`main > pathtracing` for the tracer inside the unlabelled main stage), read from `VK_AMD_buffer_marker` markers at
  every debug-label scope or from `VK_NV_device_diagnostic_checkpoints`, or, with neither, the scopes each frame
  recorded; then `vkGetDeviceFaultInfoEXT`'s description, faulting address ranges and vendor codes. Each extension,
  and `VK_AMD_device_coherent_memory` for the marker buffer, is requested only where the device lists it and its
  feature; the startup log names what is on. `GpuBreadcrumbsUnit.*` test the trail, the analysis and the report with
  fake markers, `Integration.SimulatedDeviceLossLogsTheBreadcrumbsOfEachImagesLastFrameOnce` the block after a
  simulated loss. How to read the block: `docs/source/gpu-golden-testing.md`.
- The editor's PATH TRACING section has the Rust editor's **White furnace** row (a white surface everywhere under a
  uniform sky of radiance 1, without the sun; Rust's `FurnaceSettings` defaults, off by default) and its **Restart
  accumulation** button (plan C8), and its **Accumulated** row reads the renderer's sample count,
  `RendererFeedback::pathTracingAccumulatedSamples`, in place of frames times the current samples per pixel. The
  furnace, the editor's or `KATAGLYPHIS_PT_FURNACE`'s, is part of the path tracer's history key, so toggling it or
  changing its surface restarts the mean. `GoldenRender.PathTracingRestartAndTheFurnaceFollowTheEditor` grades both.
- Editor parity with the Rust viewer (plan C9). F12 saves a screenshot without the editor as
  `screenshots/screenshot-NNN.png` below the working directory (the first number not taken), rendered at Rust's size
  as the F12 entry under Changed says; one worker encodes and writes the PNGs in order. `BeschleunigerBallett [model]` starts with a `.gltf`, `.glb` or `.obj` before
  `KATAGLYPHIS_MODEL_OVERRIDE` and the default scene; a missing or unusable file is logged and the start goes on, a
  second path is a usage error. A model dropped on the window replaces the scene through the asynchronous load, the old
  scene drawing until it lands and staying when the load fails; a drop during a running parse waits for it to end
  instead of freezing the window, and a file whose name the Windows code page cannot hold is skipped with a warning.
  The Camera tab has Rust's Fly speed (W A S D's units per second, 0.001 to 1e6 on a log scale with three significant
  digits, default 10), which a framed load fits to the scene; the Skybox's inspector title reads Procedural without a
  cube map, and the Sky tab says so. Tests: `Integration.F12RendersTheShotWithoutTheEditorOrItsViewport`,
  `GoldenRender.F12RendersTheSceneOffscreenAtRustsSize`,
  `Integration.ADroppedModelReplacesTheSceneThroughTheAsynchronousLoad`,
  `Integration.TheFlySpeedSetsTheCamerasTravelPerSecond`, `GoldenRender.TheSkyboxTitleSaysWhetherACubeMapLoaded`,
  the CPU suites `CommandLineUnit`, `ScreenshotWriterUnit`, `CaptureFenceUnit`, `ModelReplaceUnit` and
  `FlySpeedUnit`, `StudioWidgetsUnit`'s log slider, and
  `BuildIntegrity.TheFlySpeedTakesOxidantsDefaultAndRange`, `TheEditorsShortcutKeysAreTheRustEditors`,
  `GettingStartedListsTheEditorsKeys` and `EveryFlagIsInAFileHelpLists`.
- Material shaders for a device without `shaderSampledImageArrayNonUniformIndexing` (plan C15). Every material module
  declared `SampledImageArrayNonUniformIndexing`, which is invalid usage on such a device. Every texture subscript now
  goes through `material_texture_index`, which reads the link-time constant `kUniformTextureIndex`. The new
  `rasterizer_uniform_index.slang`, `deferred_uniform_index.slang` and `shadow_map_uniform_index.slang` include their
  base under `KATAGLYPHIS_UNIFORM_TEXTURE_INDEX`, and the manifest compiles them beside it into SPIR-V without
  `NonUniformResourceIndex`. `VulkanDevice` picks the set from both sampled-image indexing features once and logs it;
  without `shaderSampledImageArrayDynamicIndexing` neither set is valid, and it logs a warning naming that feature.
  `KATAGLYPHIS_FORCE_UNIFORM_TEXTURE_INDEX` picks the twins on a device that has both. The forward, transparent,
  prepass, G-buffer and both shadow pipelines load `materialShaderPath`'s choice. The default modules are
  byte-identical to before. In a twin, a slot that varies within one draw (an OBJ shape with several materials) may
  sample the wrong texture. The Raspberry Pi 5 still cannot load the twins: `vulkaninfo` on V3D 7.1.7 with Mesa 26.2.7
  reports `shaderInt64`, `shaderSampledImageArrayDynamicIndexing`, `descriptorIndexing`, `runtimeDescriptorArray` and
  `descriptorBindingPartiallyBound` false, and 16 sampled images and 24 samplers per stage against 128 slots; a
  `BACKLOG.md` item holds the rest. `PhysicalDeviceChoicesUnit.*`,
  `BuildIntegrity.UniformIndexTwinsWrapTheirBaseAndEveryMaterialPipelinePicksOne`,
  `BuildIntegrity.UniformIndexTwinsDeclareNoNonUniformIndexing` and
  `GoldenRender.UniformIndexTwinsDrawTheDefaultFramesWhenEachDrawHasOneMaterial`, which draws the twins on llvmpipe.
- Linux CI compares the two renderers' frames (plan X1). The `static-analysis` job's last step,
  `scripts/linux/compare-renderer-pixels.sh --require-frames`, renders Dinosaurs on llvmpipe with
  `GoldenRender.RendersNonBlankFrame` (through `run-ctest.sh --virtual-display`) and with OxidANT's `headless_render`,
  and `compareRendererFrames` grades both PNGs with `GoldenMetrics.hpp`'s verdict: a luma standard deviation above 2,
  more than 5 % of the pixels above level 8, more than 8 luminance buckets, and the Rust mean within 0.5 to 4 times
  the C++ mean. Its exit codes are `Compare-RendererPixels.ps1`'s; a capture that fails, or leaves no frame, fails
  the step, and both frames upload as `renderer-frames-<arch>`. `RendersNonBlankFrame` writes the frame it graded to
  `KATAGLYPHIS_GRADED_FRAME_PNG`. On aarch64 llvmpipe both pass (C++ mean 116.9, Rust 218.2, ratio 1.87). There the
  Rust half runs at 128-bit vectors without Mesa's shader cache: at the image's 256 bits it draws noise, which the
  verdict passes, and the cache, keyed on no vector width, hands it the golden's 256-bit shaders, on which it
  segfaulted (the hub's `failure-modes.md` has the trap).

### Changed

- The punctual lights' shadow cubes draw every caster without a MASK material through a depth-only pipeline too
  (BACKLOG P3), as the cascades do: `PunctualShadowMaps` ran the alpha-test fragment stage for every caster on six
  faces per light. Measured on llvmpipe (aarch64, 6 CPUs, Release with the commit suite, `point_light.gltf` with a
  card, two shadowed lights at 512): `PunctualShadows` 4.2-4.4 ms before, 3.7-4.1 after; the scene has two casters,
  so the saving grows with the casters a light reaches. Every shadow and punctual-light golden logs the same values.
  `GoldenRender.MaskCardCastsItsCutoutIntoThePunctualShadowCubes` lays a MASK card under the red point light, holds
  its shadow to its checkerboard against an OPAQUE twin's and counts the draws the alpha-test pipeline took.

- The sun's cascades draw every caster without a MASK material through a depth-only pipeline (BACKLOG P3). The
  pass ran the alpha-test fragment stage, which fetches the object's material per fragment and may discard, for every
  caster, so llvmpipe shaded and tested depth late on each one. Measured on llvmpipe (aarch64, 6 CPUs, Release with the
  commit suite, `RendersNonBlankFrame` on Dinosaurs, 3 cascades at 2048): `ShadowCascades` 178-182 ms before,
  110-120 after; Forward stayed 73-87. Each cascade's view costs about 60 ms, vertex and clipping about 35 of the 180,
  the clear 6, the fragment stage about 65, and every Dinosaurs mesh lies in every cascade, so culling per cascade would
  skip nothing. `GoldenRender.MaskCardCastsItsCutoutIntoTheCascades` holds a MASK card's shadow to its checkerboard
  against an OPAQUE twin's and counts the draws each pipeline took. In the Debug ASan build the pass fell from about
  1350 ms to 456-511, which put Main's share past its 0.37, so `gpu-timing-budgets.json`'s `wsl-aarch64-llvmpipe` is
  re-derived from five new dumps.

- Model uploads no longer wait for the GPU (BACKLOG P3). Each staging-ring fill is submitted without a fence through
  the renderer's `UploadQueue`, which frees its ring once a timeline semaphore reports the copies done; at most two
  rings are in flight. On a device with a transfer-only (else compute-only) queue family the fills copy there and are
  released to the graphics queue, whose acquire waits on the copies; on one family, as llvmpipe's, they stay on the
  graphics queue. The startup log names the route and both queue families. Timeline semaphores are now a device
  requirement. Tests:
  `Integration.AModelUploadSubmitsWithoutTheCpuWaitingForTheGpu`,
  `Integration.AnAsyncLoadLandsWithoutTheCpuWaitingForItsUpload`,
  `Integration.AFillHandedOverInASubmitOfItsOwnDrawsAsAFenceWaitedFillDoes`,
  `Integration.FillsPastTheRingReuseItsBytesOnlyOnceTheirCopiesEnd`,
  `Integration.AFillWhoseRingWaitEndsEarlyTakesANewRingInsteadOfWaitingAgain`,
  `Integration.AFillWhoseVulkanCallFailsReportsItAndLeavesNothingPending`,
  `Integration.TheStartupLogNamesTheUploadRouteAndBothQueueFamilies`, `UploadRouteUnit`.
- A ray-tracing device's model load no longer waits for its acceleration structures (BACKLOG P3). `ASManager` built
  the new BLAS, queried their compacted sizes, copied them compacted, uploaded the TLAS instances and built the TLAS in
  five fence-waited submits on the graphics queue, so the landing frame waited out the frames in flight and every
  build. The object-description and light uploads before them still wait (a follow-up). The BLAS and the TLAS now
  share one submit without a fence, a barrier between them, and a timeline semaphore tells when it is done; its scratch,
  staging and command buffer are freed then (`collect`, once a frame). The compaction follows in a later frame, once
  the sizes are readable without a wait: the copies and an in-place TLAS update that points the instances at them
  share one submit, and the originals go once it is done. Every host wait goes through one counted helper. Tests:
  `Integration.ALoadOnARayTracingDeviceBuildsItsAccelerationStructuresWithoutACpuWait` counts the submits and waits
  and in-place TLAS updates and compares the landing frame with a compacted one; `Integration.ABlasBuildKeepsItsScratchUntilTheGpuIsDone`
  holds a build behind a gate, sees the load return with it unfinished and checks its scratch stays; `BuildIntegrity.AccelerationStructureBuildsNeverWaitOnTheCpu`
  keeps the waits out of `ASManager.cpp`.
- The rest of the scene targets exist only while their feature draws (BACKLOG P3), as Rust's pool backs what a frame
  declares: the path tracer's history and the traced depth while a traced mode draws, the clouds' two targets while
  the clouds do, the forward path's SSAO prepass depth while SSAO runs in a raster frame. A raster frame without
  clouds holds 24.5 B/px forward and 40.5 deferred instead of 54.5 and 70.5, 20.5 forward without SSAO. A switch off
  retires the targets through `FrameRetireQueue`; only a raster-traced switch still drains, for the clouds' depth;
  each image's cloud bindings and traced set are rewritten before it records, and with the clouds off post and the
  bloom bind the HDR target in the clouds' place. A new path-tracing history starts the mean over.
  `Integration.FeatureTargetsExistOnlyWhileTheirFeatureDraws` switches each off and on and checks the allocator, and
  that the SSAO and clouds switches drain nothing.
- A model move that changes the light count, reallocates the punctual shadow cubes or finds no TLAS to update no
  longer drains the device (BACKLOG P3). Its full refresh already retired the old punctual-light buffer, cubes and
  TLAS through `FrameRetireQueue` and marked every image's scene descriptors stale, as a replace does, so the drain in
  front of it went. Tests: `GoldenRender.ALightCountChangeOnAMoveRetiresInsteadOfDrainingInForward` and
  `...WhenRaytraced` edit `point_light.gltf`'s lights to none, both and the red point alone, move the plane each time
  and count no drain, a reallocated cube array that outlives its frames in flight and, traced, a TLAS build; the
  pools on the plane follow every edit.
- Two P3 items measured; the renderer keeps both behaviours. **The cascades keep the scene rect's frustum** with the
  editor's docks open: the docks are opaque, and the whole image's frustum would give every pixel the rect shows 1.56x,
  1.70x and 1.73x the texel size in the three default cascades (1200x768, the default docks; 1.00x undocked, as F1,
  F12 and the goldens draw). OxidANT's `CascadeLens` fits the free rect too.
  `GoldenRender.ShadowUnderTheEditorDocksTakesACoarserCascade` now reads the renderer's fit (`cascadeFit()`): each box
  must match the scene rect's frustum, the image's must cost at least 1.3x the texel size, and none of the rect's core
  pixels may miss the selected box (fails with the image's aspect passed to the fit). **F12 keeps its two resizes**: on
  llvmpipe (Debug) they take 13-25 ms together against 120-240 ms for the shot of a card and 1,960-2,090 ms for
  Dinosaurs, and the drain before them 0.5-1.2 ms, so a second set of scene targets would save about 1 % of a real
  scene's shot.
- A finished model load no longer stalls the C++ frame path (BACKLOG P2, follows C7). A model's mesh buffers (vertex,
  index, material ids, materials) stage through the same `UploadBatch` ring as its textures (renamed from
  `TextureUploadBatch`), so a model pays one fence-waited submit per ring fill instead of four per mesh. A finished
  replace or startup load drains nothing: the replaced models, object-description and punctual-light buffers, punctual
  shadow cubes (reallocated when the shadowed-light count changes) and BLAS and TLAS go to the renderer's
  `FrameRetireQueue`, released once the in-flight fence of the last frame submitted before them has signaled, and each
  swapchain image's scene descriptors are rewritten just before that image records next. `addModel` still drains. Tests:
  `Integration.AModelsMeshesUploadInTheSubmitItsTexturesTake` (one submit for a four-mesh cube, 17 before),
  `Integration.AReplacedModelOutlivesTheFramesInFlightThatDrewIt` (a replace that keeps the cubes and one that
  reallocates them), `Integration.ALibraryPickThatFailsToLoadKeepsTheSceneDrawing` (a broken row through the new
  `sceneConfig::addModelRowForTesting` seam) and `FrameRetireQueueUnit.*`.
- The decided cross-renderer shadow rules (plan C11, owner 2026-11-19; OxidANT pin `9e801d9`). **Cascades**: `cascaded_shadow.slang` takes OxidANT's new `find_cascade`, which
  both renderers share: a point the selected cascade's box misses takes the first coarser box that holds it, where
  C++ counted it as lit. That happens under the editor's docks, where the image shows ground outside the frustum
  the cascades are fit to: `GoldenRender.ShadowUnderTheEditorDocksTakesACoarserCascade` (under the rig's slab, 20
  units of logarithmic splits) finds 44,296 core shadow pixels the selected box misses and a coarser one holds, and
  none of them lit, forward and deferred. **BLEND**: a BLEND material casts the opaque shadow in every mode, which
  C++ did and OxidANT's raster did not; `GoldenRender.BlendSlabCastsAnOpaqueShadowInEveryMode` grades the rig with a
  25 %-opaque BLEND slab at Ambient 0: 0 of 54,690 core shadow pixels lit in forward, deferred, ray-traced and
  path-traced frames, the lit ground at 1.02. The sky rule (a path-traced camera miss shows the drawn sky) and the AO
  rule were in already.

- `Resources/assets.lock` pins AssetANT's `Colosseum-web-v2` (published after the owner's okay): v1's GLB
  with its meshes compressed by gltfpack 1.3 (`-kv -ke -vpf -vtf -vp 16 -vt 16 -cc`, `EXT_meshopt_compression`), which
  both renderers read since N4, so the demo's `Colosseum-web.glb` shrinks from 61.2 to 25.1 MB and the archive from
  18.4 to 15.8 MB. Textures, materials, the active camera and every triangle are v1's; the six cameras and the sun keep their
  nodes' names and lose their own. In the golden harness's frame at `Kamera_Arena` 0.16 % of the pixels (1,486) differ
  by more than 64, slivers where coplanar pavilion faces swap; gltfpack's default 14 bits gave 3,953, and its integer default (no `-vpf -vtf`) warns of 161 % position
  and 64 % UV error on the 8 km ground and tiling UVs.

- F12 renders Rust's shot (BACKLOG P3): the scene at 1920x1080 with the full-frame camera, no editor and no scene
  viewport remap, through post and FXAA into an offscreen target, as Rust's `render_to_pixels`, instead of copying the
  drawn frame's viewport. After the frame F12 came in is presented, the renderer drains the device, sizes every stage
  to the shot (`outputExtent()` returns it meanwhile), records one command buffer, waits for its own fence, the one
  readback, and sizes the stages back; the path tracer's history goes aside and back, so the mean on screen goes on.
  `RenderStageFrame`'s `swapchainImage`, `swapchainImageView` and `swapchainFormat` are `outputImage`,
  `outputImageView` and `outputFormat`, with `outputLayout`, the layout post leaves the output in, which an added
  stage hands it back in, and `drawsEditor`. Tests: `GoldenRender.F12RendersTheSceneOffscreenAtRustsSize` (a square
  card as many columns as rows at 1920x1080, through FXAA and without, the window's frame unchanged),
  `Integration.F12RendersTheShotWithoutTheEditorOrItsViewport` (the docked shot is the hidden editor's),
  `GoldenRender.F12KeepsThePathTracedMeanOnScreen` and `BuildIntegrity.TheShotIsTheRustViewersSize`.
- The C++ frame path stalls less (plan C7). The editor's library pick loads on the `AsyncModelParse` worker as a
  drop does: the old scene draws until the new one lands, a pick that does not load keeps it (the synchronous
  `Scene::reloadModel` emptied it first), and a pick during a running parse waits instead of joining it on the frame
  thread. PSD and PIC textures, the last ones the device thread decoded, decode with stb on the parsing thread into
  the RGBA8 chain every other texture arrives as. A model's textures upload through one staging ring
  (`TextureUploadBatch`, up to 64 MiB), one fence-waited submit per fill instead of one per texture. The TLAS is built
  with `eAllowUpdate`: an editor move of the model updates it, and the punctual-light rows, in the next frame's
  command buffer instead of a device drain and a rebuild, and restarts the path-traced mean itself. `addModel` stays
  synchronous.
- One rule for the frame metrics. The whole-frame luma metrics moved from the golden harness into `GoldenMetrics.hpp`
  beside `FrameStructure`, the thresholds `RendersNonBlankFrame` grades with. A luminance bucket is the nearest level
  in C++ and PowerShell alike: the goldens truncated, which put 62 of the 256 grey levels a bucket low, and
  `Compare-RendererPixels.ps1` rounded halves to even; its luma moves from Rec. 601 to the goldens' Rec. 709. Its
  metrics live in `Compare-Renderer.Common.psm1`, and its C++ capture is `RendersNonBlankFrame`'s frame (6 frames)
  instead of `DISABLED_DumpsFrameToPng`'s (50). Tests: 10 `GoldenMetrics` and 5 `RendererFrameVerdict` CPU tests, two
  Pester cases (Rec. 709 and the grey ramp's 256 buckets).

- The 12 Pester suites under `scripts/windows/tests` speak Pester 5 and run under 6.2.0, the hub's `:latest` copy;
  `windows-x64.yml`'s two Pester steps and `submodule-pins.yml` pin 6.2.0 instead of 3.4.0.
  `Should Be` and its kin take their dashed forms, and file- and block-level setup moved into `BeforeAll`, which Pester
  5 and 6 run after discovering a file; what it sets for the tests is a `$script:` variable. `Resolve-BuildModule`'s
  missing-module case uses `Should -Throw -PassThru`, which 3.4.0 could not. All 78 tests pass under 6.2.0 locally,
  three runs in a row, as under 3.4.0 before, and the hub's lint gate finds no trap and no analyzer warning. The
  Linux mutation driver `scripts/linux/tests/test-msix-license.ps1` runs `MsixLogoWiring` under the image's Pester
  instead of the hub harness's `Describe` and `It`, which have no `BeforeAll`; the `msix.*` entries bite again.
- The skybox's bake feathers its sun mask (OxidANT pin `8ec3cdc`). The cap that brings every channel within 10 degrees
  of the sky's sun down to the 12-degree ring now fades out by 12 degrees (OxidANT's `sun_masked`, a smoothstep in the
  cosine), so the photo's green and blue glow, which outshines the ring, no longer jumps back at 10 degrees, and a
  near-mirror facing the sun shows no circle. `sun_mask.json` gains six feather cases, which
  `Integration.SharedSlangKernelsMeetTheirVectors` checks on the SPIR-V. The goldens the sun mask moved hold and dim
  a little: on aarch64 llvmpipe `AMirrorFacingThePhotoSunReflectsTheSkyAroundIt` reads 0.905 of the drawn ring in
  forward and ray tracing (0.908 with the hard edge), 0.901 deferred (0.903) and 0.923 path traced (unchanged), and
  `TheSkyLightsShadowedGroundInEveryRasterAndRayTracedFrame`'s shadowed ground went from (0.0496, 0.0759, 0.1663) to
  (0.0495, 0.0754, 0.1642).

- One set of C++ scene targets for every frame in flight (plan C6 step 1). The HDR target, the G-buffer and FXAA's
  intermediate were one per swapchain image, and both raster paths' targets always existed; now one HDR target
  serves forward, deferred, ray and path tracing, and only the picked raster path's depth or G-buffer exists, made
  on its first frame and freed by the switch away, as the Rust renderer's transient pool keeps only what a frame
  declares (`ensureRasterPathTargets`). Each target's first barrier in a frame waits out the previous frame's reads,
  which the per-image fence covered before; sync validation over every GPU suite found no hazard, and with the
  forward pass's colour barrier emptied it reports the `WRITE_AFTER_READ` against the previous frame's post. Every
  extent-sized image together held 206.5 bytes a pixel on llvmpipe (4 swapchain images) and now holds 54.5 forward
  and 70.5 deferred: at 1080p 108 and 139 MiB instead of 408. Every scene target takes its size from
  `VulkanRenderer::sceneExtent()`, the one place a render scale will change. The goldens' frames are byte-identical;
  `Integration.SceneTargetsAreOneSetOfTheDrawnRasterPath` and
  `GoldenRender.SharedSceneTargetsAreFreeOfCrossFrameHazards` pin the set and its barriers.
- A KTX2 texture uploads as the blocks the device samples instead of an RGBA8 chain (plan B5 step 3, OxidANT pin
  `f0a325e`). `VulkanDevice` enables `textureCompressionBC`, `ETC2` and `ASTC_LDR` where offered and counts a family
  when each of its formats, sRGB and UNORM, samples, filters linearly and takes a copy (`BlockSupport`,
  `scene/TextureFit.hpp`); the renderer hands that and `maxImageDimension2D` to the scene, whose loads pass them to
  OxidANT's loader, which transcodes a Basis payload once to BC7, else ETC2, else ASTC 4x4, and keeps a BCn KTX2 as
  stored where its base is whole 4x4 blocks and a level of whole blocks fits the side. `GltfTexture` carries a format
  tag and the packed levels; `Texture::createFromLevels` uploads either through one path, `planChainUpload` starting a
  block chain at whole blocks, and `Texture::getFormat` reports the image's format. PNG and JPEG stay RGBA8, so
  `Colosseum-gltf` is unchanged. Its 69 images encoded as UASTC KTX2 (a local measurement scene) now take 190 MiB
  of device memory as BC7 instead of 760 MiB, and the parse peaks at 711-714 MiB instead of 1363-1416 MiB.
- The path tracer dispatches a frame in 256 px tiles and sample chunks (plan C8), Rust's `plan()` ported to
  `planPathTracingDispatches`: no dispatch traces more than 4 M path segments, where at the editor's maxima (64 paths
  of 16 bounces) one dispatch put about 2,000 rays into every pixel, past what Windows' 2 s TDR allows a slow GPU.
  A compute barrier orders each dispatch after the one before, as wgpu orders Rust's. The running mean counts
  samples, not frames, and each sample seeds its RNG from its index in the mean, so a split changes only the float
  summation order. Every path-traced frame draws other samples than before: the path-traced goldens held their
  bounds on Linux x64's llvmpipe and Windows x64's lavapipe, and the four riscv64 light variants on aarch64 llvmpipe
  (the furnace rig 0.9997); the riscv64 shards themselves have not run on it. The renderer logs the plan whenever
  its dispatches, samples or bounces change, and `KATAGLYPHIS_PT_DISPATCH_SEGMENTS` lowers the budget, never raises
  it. `GoldenRender.PathTracingSplitsAFrameWithoutChangingItsMean` splits a frame into 60 one-sample dispatches and
  matches the 15-dispatch frame within one half-float step.

### Fixed

- Every renderer idle wait ends the run on a failure (BACKLOG P3, follows C10): the raster-path target switch, the
  shader hot reload, the cloud-depth rebind, a shadow-resolution change, a move's full refresh, `addModel` and
  `removeRenderStage` dropped their `waitIdle` result and rebuilt on a lost device; they now go through
  `waitForDeviceIdleOrEndRun`, as the swapchain recreation and the screenshot do. The single-use submit's
  `queue.waitIdle()` fallback reports a failure instead of freeing a buffer that may still be pending.
  `Integration.AFailedIdleWaitBeforeAHotReloadOrARasterPathSwitchEndsTheRun` and
  `BuildIntegrity.EveryIdleWaitResultIsChecked` (one exemption, the destructor's drain).
- The renderer comparison compares the renderers, not two framings (BACKLOG P2, owner decision 2026-11-28; OxidANT
  pin `1205c4f`). The Rust frame of Dinosaurs read 1.87 times the C++ mean because OxidANT's `headless_render` orbited
  among the skeletons under the procedural sky while the golden looks on from (0, 6, 26) under the fetched cube.
  Neither renderer was off: with one view, sky and post the means agree within 0.2 % on llvmpipe. Both
  `compare-renderer-pixels.sh` and `Compare-RendererPixels.ps1` now hand `headless_render` the golden's camera, sky
  (`KATAGLYPHIS_SKYBOX_DIR` or the fetched cube) and post (`--plain-post`), held to `frame_golden_view` by
  `BuildIntegrity.RendererComparisonDrawsTheRustFrameFromTheGoldensView`, and the Rust mean must lie within 0.9 to
  1.1 times the C++ mean, not 0.5 to 4 (`GoldenMetrics.hpp` and the PowerShell copy, which a Pester case pins).
- Both renderers build a texture's mip chain the same way (OxidANT pin `8d3c2dc`). A Basis KTX2 whose base is
  not whole 4x4 blocks keeps the file's levels in the Rust renderer too, where it box-filtered level 0; a decoded
  BC chain shorter than full is completed down to 1x1 there too, as the C++ engine's loader completes it; a block
  chain keeps the file's levels in both. A BC5 in a colour slot now reads linear in the C++ engine when it is
  decoded too, as its blocks read on a device with BC and as the Rust renderer reads it: BC5 has no sRGB variant,
  and the engine halved and uploaded it as sRGB, so it looked different on a device without BC. The Rust
  renderer's chain and colour space are now `levels::ktx2_chain`'s for every KTX2 fixture under six device support
  sets, which a unit test compares. An animated WebP, which `EXT_texture_webp` asks not to be, decodes to its first
  frame in both and logs a warning. The Rust renderer's CPU chain budget no longer counts a level the chain shares
  with the scene's image. The C++ side: `GltfParseUnit.APartialBlockBasisArrivesAsTheFilesLevelsOnEveryDevice`,
  `GltfParseUnit.AOneLevelBcKtx2IsCompletedWhereDecodedAndKeptWhereSampled`,
  `GltfParseUnit.ABc5Ktx2InAColourSlotReadsLinearWhereDecodedAndWhereSampled`, and the facts
  `OxidantFixtures/GltfFixtureRoundTrip` checks for the animated WebP's first frame.
- A device loss first seen by a swapchain recreation's idle wait (a resize, or a present out of date, while the GPU
  hangs) ends the run as a failure and rebuilds nothing. The wait's result was dropped, and the recreation went on
  into `vkCreateSwapchainKHR`, whose failure aborts.
  `Integration.ALossFirstSeenBySwapchainRecreationLogsTheBreadcrumbsAndRebuildsNothing`.
- `--help` lists `--gpu` and `--check_resources`: abseil shows only the flags of a file named after the program,
  and `main` lives in `Main.cpp`, so it printed "No flags matched".
- The `KATAGLYPHIS_GPU_TIMING_JSON` export leaves out the load frame, the first frame recorded after new geometry
  arrives: on llvmpipe it compiles the scene's pipelines (Forward 1070 ms against 525-545), and it was one of the
  three frames a `RendersNonBlankFrame` dump holds. `renderer/GpuTimingExportTotals.hpp` marks the slice that frame
  records, not the first one read back, which a mailbox chain may hand back from another image; a recording the
  benchmark never submits passes the mark on. The editor's average keeps the frame until it leaves its 32-frame
  window. `gpu-timing-budgets.json`'s `wsl-aarch64-llvmpipe` entry names its `build`, Debug with ASan and UBSan,
  whose interceptors slow llvmpipe's mesh passes 7-9 times, and `Test-GpuTimingBudget.ps1` prints it, so a Profile
  dump checked against that budget shows why it passes. On aarch64 llvmpipe in the CI image the 30 frames of
  `GoldenRender.GpuTimingJsonDumpIsWrittenAndSane` dump 26 (31 recorded, four swapchain images, the load frame
  out), and a cold Mesa cache dumps Forward 796 ms against 792 and 1031 warm, though its run takes 53 s against
  32-34. `GpuTimingExportUnit.TheDumpLeavesOutTheSliceTheLoadFrameRecorded`,
  `GpuTimingExportUnit.ARecordingNeverSubmittedLeavesTheLoadFrameToTheNextOne` and
  `GpuTimingUnit.RestartMarksTheSliceTheNextFrameRecords` run fake timing sequences, `test-gpu-timing-export.sh`
  runs three against the header alone as the test of five `gpu-timing.*` mutation recipes, each of which bites, and
  two Pester cases hold the `build` field.
- The profiling job's gcc build takes two units at a time too (`--mb-per-job 6500`): on arm64 run 46036623338
  (1721d469) lost its runner at 619 of 625 steps with `VulkanRenderer.ixx` compiling, at the default three jobs.
- The riscv64 lane's `raster` GPU shard is four, `raster-1` to `raster-4`, each every fourth of its tests by ctest
  number: as one job it passed GitHub's 6 h limit (run 45969392334 was cancelled with 64 of 95 tests done in 5.7 h).
  Split in three (run 46021554231) the slowest job took 4 h 46 on a slow runner; split in four, the same test times
  come to 2.3-2.9 h per shard.
- CI's gcc job (ASan, UBSan and coverage) builds two units at a time on a 16 GB runner, not three
  (`--mb-per-job 6500`): a GCC unit that imports an engine module holds 5-6 GB, and at three jobs the runner was
  killed in the engine's module units, both attempts of run 45878827600 on 5befb4aa (`VulkanRenderer.ixx` among the
  last units started each time).

## [1.7.1] - 2026-11-26

### Added

- `--check_resources` finds and reads every shader, the default scene and the UI font, prints where each was
  found, and exits 0 or 1, with no window or GPU. The Linux clean-host check (.deb, tarball, AppImage), the
  Windows x64 lane (the portable tree and the MSI, installed with `msiexec`) and the Windows arm64 lane (the
  portable tree and the NSIS setup) run it from another working directory. `InstallPathsUnit` and
  `scripts/linux/tests/test-install-paths.sh` with six mutation recipes hold the search order and the per-user
  folders.

### Changed

- The program and its packages are called BeschleunigerBallett, no longer GraphicsEngine: the executable, the
  window title, `--version`, the installer and Start-menu names, the install folder, the desktop entry, the
  AppStream id (`de.jonasheinle.BeschleunigerBallett`) and the icon. Package files are named
  `BeschleunigerBallett-<version>-<OS>-<arch>`, e.g. `BeschleunigerBallett-1.7.1-Windows-x86_64.msi`, without the
  build type and compiler. The MSI keeps its upgrade code, so 1.7.1 replaces an installed 1.7.0. The MSIX keeps
  its identity `GraphicsEngine` so it upgrades too; only its display name changed. The .deb
  `beschleunigerballett` replaces and conflicts with `graphicsengine`.
- The two giant suites are split by subject: `goldenRenderSuite.cpp` into seven `goldenRender<Subject>Suite.cpp`
  (645-1422 lines) over the header-only `GoldenRenderHarness.hpp`, `buildIntegritySuite.cpp` into 24
  `buildIntegrity<Subject>Suite.cpp` (283-670 lines) over `BuildIntegrityScan.hpp`/`.cpp`. Every test keeps its name:
  the sorted test list is the same 888. On arm64 Debug a build-integrity unit peaks at 0.4-1.1 GB of anonymous memory
  under GCC, 2.2 GB for the one that imports a module (3.1 GB as one unit), and at 0.2-0.55 GB under clang (1.1 GB).
  A golden unit cannot shrink: the renderer import alone holds 4.9 GB under GCC whatever follows it, so each of the
  seven peaks at 5.7 GB (5.8 GB as one unit) and the goldens cost GCC 459 s of CPU instead of 121 s; hence seven
  files, not one per few hundred lines. Under GCC the commit-suite files that import the renderer compile one at a time,
  an OBJECT library in the Ninja pool `kataglyphis_heavy_tests`: two golden units side by side were OOM-killed at -j2
  in a 12 GB container, and pooled the -j2 build peaks at 9.5 GB. `ViolationListsGoThroughTheSharedJoiner` reads every
  build-integrity file, and `NoTranslationUnitIncludesAHeaderAfterAnImport` counts the include of a header that imports
  (`GoldenRenderHarness.hpp`) as an import.
- The suites and fuzz targets build like the product (ANTfrastructure CON295 (c)): `commitTestSuite`,
  `compileTestSuite` and `perfTestSuite` lose `-w` (`/w`) and take the project's warnings from `VulkanEngineCore`,
  the fuzz targets link `myproject_warnings`, and all of them set `COMPILE_WARNING_AS_ERROR`. GoogleTest, Google
  Benchmark and FuzzTest (with what it fetches) are SYSTEM. On arm64 Debug `-w` had hidden 77 own warnings under clang
  and 66 under GCC; all are fixed without changing what a test checks: six suites stop re-defining `GLM_FORCE_*`,
  `sharedShaderVectorsSuite` names every member of its Vulkan structs, and the rest are casts, unsigned indices and
  unused names. The suites' 24 `getenv` reads go through `common/EnvironmentVariable.hpp`, as the engine's do, which
  leaves clang-cl nothing to report.
  `Build-Windows.ps1 -WarningCensus`, which both Windows lanes pass, grades each clang-cl build's output (the hub's
  `Invoke-CmakeConfigureAndBuild -BuildOutputLog`) with the census as lane `windows-<arch>-clangcl-<config>`; the
  hub's census reads clang-cl's `file(line,col):` lines now. `docs/source/code-quality.md` has the details.

### Fixed

- On Windows the installed program did not start. The Start-menu and desktop shortcuts start it in its `bin\`
  folder, and it looked for its shaders relative to that working directory, found none and stopped without a
  message. It now finds its files from its own location (`bin\..`, its own folder, or, in the Linux packages,
  two levels above `lib/<name>/`), in every package; only a run from the source tree still uses the working
  directory. The pipeline cache and the log are kept per user (`%LOCALAPPDATA%\BeschleunigerBallett` on Windows,
  `$XDG_CACHE_HOME/BeschleunigerBallett` and `$XDG_STATE_HOME/BeschleunigerBallett` on Linux), since `Program Files`
  cannot be written; a folder that cannot be made costs the file, not the start.
- On Windows a console window opened beside the render window. The Release program is a GUI program now;
  `--version` and `--help` still print to the terminal that started it, or to a pipe or file.
- A failed start leaves a trace: Release writes warnings and errors to that log file, and on Windows a fatal
  error shows a message box with the error and the log's path.

## [1.7.0] - 2026-11-26

Known issue: on Windows the installed program does not start (fixed in 1.7.1).

### Added

- The C++ engine lights its scenes with the skybox it draws and reads the glTF occlusion map (plan C4 stages 2-3,
  owner decision 2026-11-19): `AmbientMaps` bakes OxidANT's `ibl.slang` from the skybox's cube map, whose new
  `fs_skybox_to_cube` untonemaps the faces as `sky.slang` draws them, into the Rust renderer's maps (an irradiance
  cube, a prefiltered cube of five roughness mips and the split sum's table), after the skybox loads and on F5; the
  maps start zeroed and sampleable, so a bake that bails leaves the analytic sky. Forward, deferred and ray tracing
  read them through OxidANT's new `sky_ambient`, which Rust's forward pass and tracer share; a switched-off skybox
  lights with the analytic sky. The occlusion slot crosses the bridge (`ObjMaterial` is 208 bytes, uv1 bit 4), and
  `resolved_occlusion()` scales the ambient term only. OxidANT pin `e965d1e`.
- The C++ engine's shadows, lighting composition, G-buffer and cloud upsample come from OxidANT's shared Slang (plan
  I10): `cascade_visibility.slang`, `punctual_shadow.slang`'s `punctual_shadow_visibility`, `surface_lighting.slang`,
  `gbuffer.slang` and `cloud_upsample.slang`, each with a vector kernel both renderers check. `cascaded_shadow.slang`,
  `punctual_lights.slang` and `compute/clouds.slang` keep only their bindings and taps;
  `BuildIntegrity.NoShaderCopiesASharedLeafModule` fails a private copy, generic definitions included.
- The C++ engine and its shaders share one copy of every limit and binding slot (plan I7):
  `Resources/ShadersSlang/common/shared_constants.slang` (the descriptor bindings, `MAX_TEXTURE_COUNT`) and
  `uv1_slots.slang` hold only `static const int` lines, which `scene_types.slang` and `base_color.slang` import and
  `host_device_shared_vars.hpp` and `ObjMaterial.hpp` include; the cascade count and PCF radius come from OxidANT's
  new `limits.slang` the same way, so `MAX_CASCADES` is `CASCADE_COUNT` now. `BuildIntegrity.SharedShaderConstantsHaveOneHome`
  fails a second definition in C++ or Slang. `BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv` also compares
  each contracted struct's size, the ArrayStride of every array of it and of every buffer-address pointer to it, its
  array members' strides, and fails a member the shader emits that the contract lacks (it lacked
  `cloudAmbientTop`/`cloudAmbientBottom`).
- A scene starts at its own glTF camera, and its credit is in the About window (plan B9, owner rule 2026-11-19):
  OxidANT's framing moved out of the WebGPU renderer into `kataglyphis_render_core` (`framing.rs`, with
  `OrbitCamera` and the fly speed), and the bridge's `frame_scene` hands it the loaded file's cameras, its active one,
  its world-space box and the camera's fixed pose. A scene with a camera starts at the one
  `scenes[scene].extras.active_camera` names, else at its first; a scene without one is fitted to its bounds only
  when the fixed pose would need a far plane past 50 000 near planes (an 8 km Colosseum), and every other scene keeps
  the fixed pose, as before. A framing sets the eye, yaw and pitch (the orbit's yaw + 180 and -pitch), both clip
  planes and the fly speed, and the Camera tab's field of view and the Sun tab's shadow distance, which the renderer
  reads every frame; the next load of an unframed scene restores the fixed pose. The credit is `asset.copyright`, else the `Attribution:` and `License:` lines of AssetANT's
  `ATTRIBUTION.txt` beside the model (its first 64 KiB, a regular file only), so crytek-sponza is credited too, and a
  failed load clears it; the About window shows it under the facts,
  as OxidANT's does. `GoldenRender.ASceneWithItsOwnCameraIsDrawnFromIt` draws an unlit red card at x = 100 that only
  its camera sees, and `SceneFramingUnit` holds the rule, the convention and the credit's source.

- An analytic ambient term (BACKLOG "An analytic ambient term with an Ambient slider", plan C4 stage 1): forward,
  deferred and the closest-hit shader add OxidANT's `analytic_ambient` (`common/ambient.slang`) after the sun's
  shadow, the procedural sky's hemisphere irradiance and its reflected gradient blurred towards it by roughness
  squared, which Rust's forward pass takes without a baked environment. It takes no sun disk: `brdf_direct`'s GGX
  lobe carries the sun, and a disk here kept a glossy surface's glint inside the sun's shadow (review, OxidANT pin
  `6054002`); `GoldenRender.AMirrorInTheSunsShadowReflectsTheSkyAndNoSun` holds a smooth metal card mirroring the sun
  under the rig's slab to the brightest sky radiance per unit of Ambient in forward, deferred and ray-traced frames. Shadowed ground was black; it takes
  the sky's blue now. The Sky tab's ENVIRONMENT section has Rust's Ambient slider (0-2, default 0.35), the Sun's
  `ambient`, which reaches the shaders in `dirLight.direction.w`. The path tracer gets the sky through its misses and
  keeps its 0.35 bounce scale. `GoldenRender.TheSkyLightsShadowedGroundInEveryRasterAndRayTracedFrame` reads the
  shadow's linear radiance in forward, deferred and ray-traced frames: none at ambient 0, the sky's blue at the
  default, scaled by exactly 2 / 0.35 at the slider's top, and the same in all three. `BuildIntegrity` names the three
  readers of `dirLight.direction.w` and fails a private `analytic_ambient` or `ambient_split_sum`.
- `Integration.F5RequestsAShaderReload` presses F5 in the editor and sees the reload request reach the renderer;
  `BuildIntegrity.ShaderReloadRequestsAreInEveryBuild` fails a request site inside an `NDEBUG` block.
- The Sun's ranges hold at run time: every editor slider (`studioSlider`) clamps a Ctrl+click entry to its range
  (`StudioWidgetsUnit.ASliderHoldsItsRangeForATypedValue` types -1 and 7 into a [0, 2] slider), and a glTF's Sun is
  sanitized once at load through the bridge (`GltfParseUnit.AFilesSunArrivesInTheEditorsRanges`: colour (3, -0.5,
  inf) arrives as (1, 0, 0.92)). `EveryShaderDerivesTheLightVectorByNegation` requires `.xyz` on every
  `dirLight.direction` read but the three ambient readers' `.w`.
- The Ambient slider no longer restarts the path tracer's mean: `makePathTracingHistoryKey` keys on the light's
  direction alone (`PathTracingHistoryUnit.TheAmbientInTheLightsWDoesNotInvalidateTheHistory`).
- `ForwardLightingRespondsToTheDirectionalLight` reads its radiance-0 crop over geometry only, with the navy sky
  masked out: the cube-map sky alone had put the crop at 29.8 against the bound of 30. Geometry reads 0 over 161257
  pixels (204.6 lit); a forward sun lobe blind to the radiance stays at 115.3 and fails.

- `security-audit.yml` calls the hub's lockfile audit: osv-scanner over `uv.lock`, where a new HIGH or CRITICAL
  advisory fails a push (a planted pyyaml 5.3 did) and the Monday run reports every one. `retry-disk-refusal.yml`
  re-runs a Linux x64, on-request or release job that `prepare-linux-ci-host` refused for disk. The code quality
  measurements grade the tree with `quality-report: true`, and `quality-report.toml` names the docs toctree, without
  which that run was incomplete. The lint gates enforce all four workflow conventions (`sha-pin`, `permissions`,
  `job-timeout`, `artifact-error`), each at 0 findings, in CI and in `run-lint-gates.sh`.
- The hub's hardening gates read the shipped binaries (CON294): the Linux release job runs `verify-elf-hardening.sh`
  on the .deb's `usr/lib/graphicsengine/GraphicsEngine`, and `Build-Windows.ps1` runs `Assert-PeHardening` over every
  `.exe` and `.dll` of the portable bundle, in both Windows lanes. On the binaries of runs 45001331996 and
  45001332269, built before the hub pin, the ELF gate found no BIND_NOW and the PE gate no CFG bit in
  `GraphicsEngine.exe`. The arm64 lane's staged gtest entries carry an empty `allowed_skips` (CON292), so a skipped
  test fails the run by name.
- `GoldenRender.TracedCameraRaysStartAtTheNearPlane`: an unlit card half the near distance in front of the eye, wider
  than the frustum there, shows in no mode, and a smaller one beyond the near plane fills the frame's centre in forward,
  ray-traced and path-traced frames; with the camera rays started at the eye, the traced frames showed the near card
  over the whole border. `BuildIntegrity.NoShaderCopiesASharedLeafModule` also fails a hand-written near- or far-plane
  unprojection, inline or through a clip-space point declared a statement before (the old cloud pass's), or the eye
  as a ray origin.
- `BuildIntegrity.NoShaderCopiesASharedLeafModule` fails a `.slang` file in either tree that keeps a private copy of
  a shared leaf module's constant, literal (3.14159, 0.045, 65000, an ACES coefficient, a ray bound), NaN check or
  function; each rule must also still match its owner, which caught the first draft's HDR literal pattern matching
  65500 instead of 65000. `NoVulkanShaderShadowsASharedModule` fails a local `.slang` named like any file in OxidANT's
  `shaders/`, since Slang imports by basename; `CloudAmbientAcesCurveIsAcesSlangs` holds `kAcesCoefficients` to
  `aces.slang`; `NoShaderRedeclaresTheFullscreenUvMapping` also fails a hand-written NDC-to-uv.
- FXAA for the C++ renderer (plan C3): post renders into a UNORM LDR intermediate per swapchain image, and a final
  `fxaa` stage runs OxidANT's `fxaa.slang` `fs_main` (behind post's `SV_VulkanVertexID` vertex) into the swapchain
  image, then the GUI. The Renderer inspector's FXAA control picks Off, Raster (the forward and deferred frames) or
  Always, the default, since forward has no MSAA. The `Fxaa` timed pass is the Rust renderer's name; it holds the GUI
  while it runs. The golden harness pins FXAA off; `GoldenRender.FxaaSmoothsTheRasterStaircaseAndLeavesFlatRegionsAlone`
  turns it on.
- `Integration.SharedSlangKernelsMeetTheirVectors` (`sharedShaderVectorsSuite.cpp`, plan X3): every vector file in
  OxidANT's `shaders/tests/vectors/` runs its kernel's SPIR-V once per case on a headless Vulkan compute device and
  checks each component against its f64 reference and tolerance; a miss names module, case and component. It loops
  over the files, so OxidANT's next module needs no edit here. OxidANT's `shader_vectors.rs` checks the WGSL of the
  same kernels against the same files. `lsanSuppressions.cpp` also names `glfwInit`: a test that only probes GLFW, as
  this one first did, finds libX11 unloaded by exit, so its known leak shows without an X11 frame.
- `VK_EXT_debug_utils` whenever the loader lists it, not only with the validation layer (plan X8), so the
  command-buffer labels reach Profile and Release captures. `debug::nameObject` names any vulkan.hpp handle: the
  per-pass targets (the forward, deferred and G-buffer attachments, the FXAA intermediate, the path-tracing
  accumulation, the traced depth) through the attachment helpers' new name argument, every graphics pipeline through
  `PipelineBuilder::setDebugName`, the compute pipelines after their SPIR-V entry (`clouds.clouds_main`) and the
  ray-tracing pipeline. Naming every other object is left for later. `VulkanInstance(false)` creates an instance
  without the layer, which `Integration.DebugLabelsAndNamesWorkWithoutTheValidationLayer` labels and names through.
- `perfTestSuite` times each bridged OxidANT entry through cxx and `guarded()`; the Rust Criterion half is OxidANT's:
  `BM_BridgeDefaultSceneSettings`, `BM_BridgeSettingRanges`, `BM_BridgeSanitize` (a NaN and a far value, so both of
  its branches run), `BM_BridgeParityViewportRemap`, `BM_BridgeParityLens`, `BM_BridgeParityModelTransform` and
  `BM_BridgeLoadGltfFlatWith` (`cube_textured.gltf`, the bridge call without `GltfLoader`'s copy into engine types).
  Their `win-9070xt-32core.json` rows are labelled placeholders from the aarch64 WSL Profile build (5-32 ns, 14 us
  for the load) until the RX 9070 XT host refreshes them.

### Changed

- A warning in the product is an error, and every Linux build holds the rest in a census (ANTfrastructure CON295 (c)
  steps 2-3, owner decision D11: fix first, then errors). `VulkanEngineCore` and `GraphicsEngine` set CMake's
  `COMPILE_WARNING_AS_ERROR` (`-Werror`, `/WX` under clang-cl); GLFW, cxx's generated bridge headers and Abseil (not
  under clang-cl, which misparses its `function_ref.h` as a system header) join the SYSTEM dependencies, so a foreign
  header's warning cannot stop the build. The suites keep `-w`. Each build of `reusable-linux.yml` tees its log into
  `logs/build-<build>.log`, and the job ends with the hub's `verify_warning_census.py` over it, one lane per build and
  arch (`x64-clang-debug` ... `arm64-gcc-profile`), against `scripts/linux/warning-census.txt`, which holds no rows:
  every lane is at zero. `docs/source/code-quality.md` has the details. The riscv64 cross build's clang 22 reports
  Abseil's `__COUNTER__` at the line that expands `ABSL_FLAG`, where clang 23 leaves it to the system header, so
  `Main.cpp` ignores `-Wc2y-extensions` around its one flag, under clang only.

- The static-analysis job always takes the runner's full disk cleanup: a runner with 91 GB free passed the 90 GB
  floor of the fast one, and with the 72 GB image beside its coverage tree, the OxidANT workspace's test build and
  clippy ran out of space (run 45743600841, 42 MB left). The 1200M sccache cap per key held its first runs: the
  cache totalled 7.45 GB of 10 on 2026-11-26, the four x64 keys at the cap, and the clang-tests build step took
  15.4-20.4 min over nine runs against 11.0-12.6 before; the owner keeps the cap.

- The skybox's bake leaves its sun to the directional Sun (owner decision 2026-11-25): `AmbientMaps` draws the
  environment twice around OxidANT's new `fs_find_sun` (`common/sun_mask.slang`), which finds the sun in the sky's own
  mips, and the second `fs_skybox_to_cube` brings every channel within 10 degrees of it down to the ring at 12
  degrees. The default photo's sun (saturated to 4 degrees, which `aces_tonemap_inverse` makes 7.24, its rays and
  glow to 10) sits at 42.6 degrees elevation, 11.3 from the default Sun, so a mask around the Sun's direction would
  miss it; the two sunlit clouds below it saturate alike, so a clamp would dim them too. The search keys on a texel's
  dimmest channel, since the glow below the disk saturates green and blue. A mirror facing that sun reflected the disk:
  `GoldenRender.AMirrorFacingThePhotoSunReflectsTheSkyAroundIt` reads 0.91 times the drawn ring around it in forward,
  deferred and ray tracing and 0.92 path traced, 4.6 and 5.1 with the mask off. The disk's 10 degrees carried about a
  sixth of an upward surface's sky light: `TheSkyLightsShadowedGroundInEveryRasterAndRayTracedFrame`'s shadowed ground
  went from (0.0593, 0.0955, 0.1834) to (0.0496, 0.0759, 0.1663) at the default Ambient. The drawn sky, the path
  tracer's camera miss and the clouds' ambient keep the sun. A bake on aarch64 llvmpipe stays at about 1.6 s (median
  1586 ms, 1659 before). `PostEncodesEachHdrTexelThroughAcesAndSrgb` grades the middle over half a stop around 0.18
  against the formula's mean over the same texels: the ±0.004 band had held the sky-lit ground by chance, 99845 texels
  before and 418 after. OxidANT pin `44c7703`.
- Both package layouts take the hub's install-tree rule (CON299): `check-deb-layout.sh` runs `check-install-tree.sh` over
  the extracted .deb, and `Build-Windows.ps1` passes `-ForbidBuildTimeFiles` to `New-PortableBundle` instead of its own
  *Bundle layout* step, so both also refuse `share/pkgconfig` and a `.a` anywhere. The static-analysis IWYU step drops its
  own `: fatal error:` count, which the hub's `code_quality_run_iwyu` has had since 2026-11-23.
- One path tracer for both renderers (plan I11, owner decisions 2026-11-19): `path_tracing.slang` runs OxidANT's
  new `common/path_integrator.slang` over ray queries, as OxidANT's tracer runs it over its compute BVH. A camera ray
  that misses shows the drawn sky (`common/drawn_sky.slang`, which `sky.slang` draws with), not a half-intensity
  gradient; a bounce that misses gets the ambient term's light, the IBL's prefiltered map or the analytic sky, times
  the Sun's Ambient slider instead of a fixed 0.35, and an Ambient change restarts the running mean. The clouds'
  depth ray takes the first sample's first pass, so each kernel keeps one closest-hit and one shadow-ray call site.
  BB's new `common/traced_hit.slang` holds the hit fetch `raytrace.rchit.slang` and the path tracer share and the
  ray queries' one MASK loop; `common/skybox_radiance.slang` is gone. The closest-hit shader's shadow rays now leave
  along the face normal and test a light's side on the shading normal, as the path tracer's do. OxidANT's new
  `drawn_sky` and `path_integrator` vector kernels run here on SPIR-V too. OxidANT pin `c84c4ea`.
- OxidANT pin 2e8688b: the Rust renderer's ray-traced mode adds the raster's ambient term, as this engine's
  ray-traced mode does since Phase 7 (`analytic_ambient`, or the baked IBL with an environment), so its shadows are
  sky-lit instead of black. No C++ change; the bridge crates are untouched.
- The deferred G-buffer takes the Rust renderer's packing (owner rule 2026-11-19): metallic in the normal's .w, -1 for
  unlit; occlusion in the albedo's alpha. The shadow maps' uv and depth-slope sign follow each target's NDC rows
  through `fullscreen.slang`.

- Both renderers sample materials through one Slang source (plan I9, owner rules 2026-11-19): OxidANT's
  `common/gltf_material.slang` holds `transform_uv` (KHR_texture_transform), `tangent_space_normal` (z rebuilt from
  xy for a two-channel BC5 map, which this engine's normal maps lacked), `apply_normal_map`, `mirror_sign` and
  `normal_transform`, `material_metallic` (now clamped to [0, 1] here too), `material_roughness` and
  `alpha_masked_out`, each of which existed three times; its vector kernel runs on both targets
  (`Integration.SharedSlangKernelsMeetTheirVectors` here). MASK is an explicit alpha mode plus cutoff: `ObjMaterial::alphaBlend`
  is `alphaMode` (`ALPHA_OPAQUE`, `ALPHA_MASK`, `ALPHA_BLEND` from OxidANT's `common/alpha_mode.slang`, which
  `ObjMaterial.hpp` includes and the bridge's `GltfMaterial::alpha_mode` carries), and no shader or the BLAS flag
  reads the cutoff's sign any more. The raster push constants shrink from 116 to 68 bytes: the vertex stage takes
  the normal transform from the model matrix's cofactor, so `invModelRows` and `common/normal_map.slang` are gone.
  `material_rules.slang`'s wrappers are `roughness_factor` and `material_masked_out`.

- **Textures are decoded in Rust, off the render thread** (BACKLOG "Texture ingest in Rust" steps 1-2, plan B5;
  OxidANT pin `d83dca1`). The bridge hands every texture slot over as a full RGBA8 mip chain, level 0 first and packed
  back to back, which `Texture::createFromLevels` uploads in one submit without a blit (a level over
  `maxImageDimension2D` is skipped, and a chain none of whose levels fits gets the default texture). OxidANT decodes
  PNG, JPEG, BMP, TGA, GIF, PNM and Radiance HDR on up to eight cores of the parse thread under a 1 GiB budget of
  decodes in flight and box-filters them with the WebGPU renderer's filter, so both renderers sample the same chains;
  channels expand and HDR is gamma-encoded as stb did. A `KHR_texture_basisu` KTX2 is preferred over the core image
  and transcoded level by level, a short KTX2 chain completed by halving, so a basisu-only glTF, which drew
  untextured, is textured: `GoldenRender.BasisuOnlyTextureDrawsItsRampInEveryMode` reads OxidANT's UASTC ramp across
  the cube in forward, deferred and ray-traced frames, and `GltfFixtureRoundTrip` its six levels. An image over
  16384x16384 pixels, read from its header, gets no slot; `Texture::createFromMemory`'s stb is left with PSD and PIC
  under the same cap, and anything else that does not decode gets no slot either instead of reaching stb.
  `Colosseum-gltf`'s 69 images make 760 MB of chains, held from the parse until the upload; OxidANT's `load_flat`
  peaks at 1.28-1.30 GiB resident there (745 MiB with the encoded files) and takes 1.44-1.49 s on 8 cores, against 0.8-1.1 s, before
  the render thread decoded each image with stb and blitted its mips. `GltfLoader::getTextures()` replaces
  `getTextureImages()`; `VulkanBufferManager::copyImageBuffer` takes a mip level and a buffer offset;
  `planChainUpload` (`scene/TextureFit.hpp`) picks the levels that fit (`TextureLoadUnit.AChainPlan*`). The bridge's
  crate budget moves from 56 to 60: GIF's `gif`, `weezl` and `color_quant` (owner), and OxidANT's new
  `kataglyphis_bridge_support`.
- **One OBJ reader, OxidANT's** (BACKLOG "One OBJ reader, in kataglyphis_assets", plan B6; OxidANT pin `7d1bea4`).
  `GltfLoader` loads `.obj` too: the bridge's `load_gltf_flat` dispatches it by extension to
  `kataglyphis_assets::obj::load_obj_flat`, the reader the WebGPU renderer opens OBJ through. It is tolerant like
  tinyobjloader (a malformed line is skipped and logged, a number that is not finite reads 0, relative indices
  resolve, a face over 2048 corners is skipped, only a file without a drawable face fails), splits polygons as
  tinyobjloader did, makes one mesh per `usemtl` run, ended by its `o`/`g` group or its material (owner
  2026-11-24), and hands every texture over as the file's bytes for stb, so BMP and TGA reach the engine without a
  re-encode; `map_d` crosses as `GltfMaterial::alpha_texture`. Every `mtllib` and texture is confined to the OBJ's
  folder like a glTF's buffers and images (owner 2026-11-24), and a texture resolves beside its `.mtl`. A corner
  without `vn` takes its own face's flat normal. The owner's material rules (2026-11-19) apply: `d` below 1 or `Tr`
  above 0 blends, a `map_Ke` without any `Ke` glows at factor 1, no `Kd` (or no `.mtl`) is white, no `Pr` and no
  `Ns` is roughness 1. Before the switch `ObjLoaderDiff` compared tinyobjloader's `ObjLoader` with the bridged
  reader triangle by triangle on all 33 OBJ files under `Resources/Models` with every AssetANT scene fetched, plus
  OxidANT's mask card: equal triangle counts everywhere; the differences were the owner's rules, tinyobjloader's
  aarch64 build fusing its quad-diagonal test (440 of Wolf-Stahl's 338794 triangles split along the other
  near-equal diagonal), `ObjLoader` sharing a corner without `vn` between the faces of a group, so it took another
  face's normal (CornellBox's boxes, sibenik, the Sulo v2 lamp; both readers' first versions did), and its merge of
  equal-valued vertices. Mesh counts: Sponza 385 (was 373 per group), Dinosaurs 3, sibenik 1087 (was 1).
- The ANTfrastructure pin moves 734ab966 -> 04981676 (renovate-local.sh): IWYU's report helpers (CON295 (a)), PIE on a
  real target (CON297), quality-report without a docs table (CON298) and the sixth workflow convention, `run-filter`,
  which grades every `workflow_run` filter as a GitHub pattern and is armed from the start (BB: 0 findings).
- Hardening runs at the project's scope, not from `myproject_enable_local_hardening` (removed): from a function its
  `CMAKE_POSITION_INDEPENDENT_CODE` reached no target, so the Linux programs were PIE only by clang's default. Now
  `GraphicsEngine` compiles with `-fPIE` and links with `-pie` beside `-z relro -z now`.
- The static-analysis job runs IWYU over the units without modules (`run-static-analysis-format.sh --only-iwyu`,
  `logs/code-quality/iwyu.txt`): suggestions are reported, a unit IWYU cannot read fails the step (35 units today, 33 with suggestions); the wrapper
  also fails a `fatal error:` line, which the hub's count of `: error:` misses (a missing header passed green).
- The Linux compiler caches are capped at `SCCACHE_CACHE_SIZE=1200M` (was 1500M): six keys held 9.49 of the
  repository's 10 GB beside CodeQL's 0.98, so a save evicted another lane's cache.
- spdlog and nlohmann_json add their headers as SYSTEM (`third_party/CMakeLists.txt`, a9333e7e; hub CON295 (c)
  step 1), so their 124 and 12 gcc warnings no longer count as this repo's.
- One set of defaults (BACKLOG "One set of defaults: the Sun, the wind and F5", plan I6): the C++ Sun is OxidANT's
  (radiance 5, warm white (1, 0.97, 0.92), towards (0.5, 0.8, 0.3), ambient 0.35; was 10, white, a light travelling
  along (-0.55, -1, -0.35) and no ambient), so `SceneSettingsDrift` compares it field by field.
  `directional_light_direction` holds the way towards the Sun, as OxidANT's `SunSettings`; `fillSceneUboDirectionalLight` turns it into the travel
  direction the shaders and cascades read (`sunTravelDirection`), a glTF Sun is published negated, and the Sun tab
  still shows and edits the way the light travels, as Rust's. The bridged Sun has its ranges in `setting_ranges()`
  and is sanitized like the other sections (clamped, NaN and infinity at the default, a zero direction straight up),
  which the drift suite holds to the editor's constants (`kMaxSunRadiance`, `kMaxAmbient`, `kMaxSunDirectionAxis`).
  The wind range was already ±100. F5, the File menu's Reload shaders and the Renderer tab's button reload the shaders
  in every build, not only Debug, as Rust's viewer. OxidANT pin `8d2bc42`.

- ANTfrastructure pin to `734ab966`, through `renovate-local.sh --submodule-path`: every Windows link passes
  `/NXCOMPAT /DYNAMICBASE /guard:cf` (CON290), so `GraphicsEngine.exe` gets the CFG bit, unset in both bundles of
  run 45001332269; every Linux link through `myproject_options` adds `-z relro -z now` (CON294), where the .deb of
  run 45001331996 shipped a PIE `GraphicsEngine` with RELRO but no BIND_NOW. The pin also brings
  `ctest-run.sh --fail-on-log-pattern` (CON291), `allowed_skips` for staged gtest entries (CON292), one `::error`
  per failed lint gate (CON293) and the ELF and PE hardening gates (CON294).
- `run-ctest.sh --virtual-display` fails a test that logs `SYNC-HAZARD` or `VUID-` through the hub's
  `--fail-on-log-pattern` (CON291), naming it; its own scan, now gone, counted `SYNC-HAZARD` alone and passed a ctest
  log holding a VUID. `Invoke-SyncValidation.ps1` fails on `VUID-` too, with a Pester case. `Invoke-LavapipeTests.ps1`
  already failed on both.
- OxidANT pin to `d0b6725`: a skin whose joints mirror space keeps its triangles' fronts out (`d0b6725`): `load_flat`
  reverses a triangle whose blended joint matrix has a negative determinant at two or three of its corners before it
  bakes the rest pose, where only the tangent sign used to flip, so such a skin drew inside out wherever back faces
  are culled. `GltfFixtureRoundTrip` takes OxidANT's `skinned_mirrored.gltf` (two single-sided cards, the left one
  placed by a joint scaled -1 in X), whose fact holds every triangle's face to its normals and two triangles left of
  the origin. No shipped scene has a skin, so no frame changes. The pin also brings the Rust renderer's VSync switch
  (`9da66be`, on by default and Fifo, as this engine's).
- OxidANT pin to `e817d6c` (plan I12): its WebGPU passes are target-neutral Slang (the IBL bake takes `fullscreen_vs`,
  whose uv a SPIR-V build of its own triangle would have mirrored; `ssao` and `gpu_cull` already took
  `fullscreen_ndc_to_uv`), and `histogram.wgsl`, the last hand-written WGSL, comes from `histogram/histogram.slang`
  through `Atomic<uint>`. The shader-targets table lists it; `ShaderSharingDocMatchesTheManifestTargets` no longer
  special-cases it, and `NoShaderRedeclaresTheFullscreenUvMapping` fails a `fullscreen` importer that builds its own
  triangle. The histogram's NaN check is `hdr_safe.slang`'s new `is_finite`, which reads the exponent bits, where
  the hand-written WGSL compared the EV with itself; `NoShaderCopiesASharedLeafModule` fails such a self-comparison.
  This engine binds none of these passes, so nothing here renders differently.
- Traced camera rays start at the near plane (owner 2026-11-19), through OxidANT `f2360d5`'s `camera_ray.slang`:
  `raytrace.rgen`, the path tracer's camera and cloud-depth rays and the cloud compute pass take
  `camera_ray_through_pixel`/`camera_ray` over `scene_types.slang`'s `clip_to_world(GlobalUBO)`, the product of the
  two inverses the UBO already carries, so the UBO layout and its gates stay as they were. A camera ray runs from the
  near plane (`TMin` 0) to the far plane (`TMax` its length) instead of from the eye (`TMin` 0.001) to 10000, as
  raster clips; later path segments keep `TRACE_TMIN`/`TRACE_TMAX`. A frame changes only where geometry lies closer
  than the near plane or beyond the far plane; no golden's does. The ray-generation shader's and the path tracer's
  `uv * 2 - 1` and the clouds' texel-to-NDC go through `fullscreen_uv_to_ndc`.
- OxidANT pin to `2d604b4` (shared Slang leaf modules, plan I8): `common/constants.slang` (`PI`, `MIN_ROUGHNESS`),
  `common/hdr_safe.slang` (`HDR_MAX`, and `hdr_safe` with the bit-test NaN check WGSL needs) and
  `common/trace_constants.slang` (`TRACE_TMIN`, `TRACE_TMAX`, `TRACE_SURFACE_OFFSET`, `TRACE_LIGHT_SPAN`) are OxidANT's,
  `aces.slang` gains `aces_tonemap_inverse` (`sky.slang`'s former `untonemapped`) and `fullscreen.slang`
  `fullscreen_ndc_to_uv`. This repo's `common/hdr_safe.slang` is gone, so `import hdr_safe;` reaches OxidANT's;
  `material_rules.slang`'s `MIN_MATERIAL_ROUGHNESS`, the path tracer's furnace 0.045 and every `0.001`, `10000.0`,
  `0.0001` and `1 - 1e-4` ray bound in `raytrace.rgen`, `raytrace.rchit` and `path_tracing` take the shared names.
  `CloudAmbient.hpp`'s CPU ACES pair reads one `kAcesCoefficients`. Every value is the one the copies held, and
  `isnan` and the bit test agree on every float, so no frame changes. The pin also brings OxidANT develop's `url`
  2.5.9 for RUSTSEC-2026-0592 (`ac40e7b`) and the CON288 work of the text and inference crates (`c10095f`,
  `5bf5639`, `c881224`), which the bridge does not build.
- OxidANT pin to `5551f29`, on OxidANT develop's `e3f554f`: glTF files with `KHR_mesh_quantization` (gltfpack's
  integer positions, normals, tangents and texture coordinates) and posed skins load through the bridge; `load_flat`
  bakes a skin's rest pose (joint world times inverse bind) and leaves unweighted vertices in mesh space; a file
  without the extension reads u8 and u16 texture coordinates normalized whatever their flag, as before.
  `GltfParseUnit.QuantizedFixturesArriveAsTheirFloatTwins` reads OxidANT's quantized cube and skinned bar against
  their float twins (positions within 2e-4, normals 1.5e-2), and `GltfFixtureRoundTrip` takes both fixtures. No
  shipped scene has a skin or quantized attributes, and `skinned_bar.gltf`'s rest pose is its bind pose, so no frame
  changes.
- The C++ shaders evaluate the GGX energy fit once per shading point (OxidANT `d0433b1`'s `brdf_direct`,
  `brdf_sampled`, `brdf_smith_k` and `sample_bounce` take it as `energy`): `rasterizer.slang` and `deferred.slang`
  once per pixel for the sun and every punctual light (`punctual_lighting` takes it too), `raytrace.rchit.slang` once
  per hit, `path_tracing.slang` once per path vertex for both NEE lights and the bounce. Each passes
  `ggx_energy(dot(N, V), roughness)`, the value `brdf_smith_k` computed itself, so no frame should change.
- `Compare-RendererTimings.ps1` compares the Rust renderer's scopes as this engine's (OxidANT `5e1d194`): its point
  and spot light cubes time as `PunctualShadows`, apart from `ShadowCascades`; its `Main` spans whichever of
  `Forward`, `GBuffer` + `DeferredLighting`, `RayTrace` or `PathTrace` drew; its traced kernels' scopes run through
  their resolve, as this `RayTrace` spans its sky fill, so `TraceResolve` is gone. `$RustOptionalPasses` takes
  `PunctualShadows` (a scene without a point or spot light records none) instead of `TraceResolve`, and `Histogram`,
  which the Rust dump's default manual exposure never records, so a real dump failed validation; `Main` is required.
  The Pester suite's Rust fixture follows, a dump without `Main` fails validation.
  `BuildIntegrity.GpuTimingMatchesTheRustRenderersTaxonomy` keeps `Post` and `CloudUpsample` as the only C++ scopes
  and checks that every shared scope nests in the same parent as the Rust `TimedPass::nested_in()` says.
- The C++ sky goes into the HDR scene target (plan C2): OxidANT's `sky/sky.slang`, through its new `vs_vulkan_main`,
  draws at depth 1 under LessOrEqual, forward between the opaque and BLEND draws, deferred after its lighting pass, and
  in a ray-traced frame wherever the primary ray missed (alpha 0, where `tracedDepth` is 1); a path-traced frame keeps
  its own camera miss. Post tonemaps the sky with the scene, a BLEND surface composites over it in linear HDR, and post
  overwrites the swapchain image instead of blending over a sky pass. The cube map enters as the radiance whose ACES
  shows the photo (`untonemapped`), so the displayed sky is unchanged; a half-transparent card over the navy sky now
  holds red 0.5 and blue half the navy's radiance in the HDR target, where it held blue 0 at alpha 0.5. The `Sky`
  timed pass is gone: `Forward`, `DeferredLighting` and `RayTrace` include the sky, as the Rust renderer's do.
- OxidANT pin to `3b813d2`, on OxidANT develop: the C2 sky entry, the C3 FXAA docs, N1's
  multiple-scattering GGX compensation, X3's vector kernels, and the Rust renderer's FXAA default moving to Always as
  here. Its review moved two more things in: `brdf.slang`'s Smith remaps floor the roughness at `MIN_ROUGHNESS` as the
  NDF does (a white metal at roughness 0 returned 1.21 of a uniform sky at n.v 0.01; every caller here clamps first,
  so no frame changes), and OxidANT's manifest builds the sky's and FXAA's SPIR-V entries this engine draws, so this
  manifest drops its three rows for them and compiles them through the import. `GoldenMetrics.hpp`'s quadrature
  floors its remap the same way.
- The furnace goldens prove what they look at: their checks expect the sky's 1, which a card the rays miss shows too.
  Each card view of `PathTracingPassesTheWhiteFurnaceTest` and `PathTracingPassesTheWhiteMetalFurnaceTest` first
  path-traces one segment, where a hit stays black (no light, no bounce) and a miss shows the sky, and its centre
  square must stay below 0.01; the rig's crop must be at least half covered by geometry there (measured 0.748). With
  the card or the rig out of view the controls fail and the old checks pass.
- `Integration.SharedSlangKernelsMeetTheirVectors` opens its compute device without probing GLFW, through
  `GpuTestGuard.hpp`'s new `SKIP_WITHOUT_HEADLESS_DEVICE`, which
  `BuildIntegrity.EveryGpuTestGuardsThroughTheSharedHeader` accepts beside `SKIP_WITHOUT_GPU`. It fails a kernel whose
  SPIR-V `LocalSize` is not 1x1x1 before dispatching one invocation per case, waits for the device after a fence
  timeout before destroying anything, and fails a short or unmapped read-back.
- `gpu-timing-budgets.json`'s `Post` budget follows its own rule, 1.5 times the slowest run: 5.7 ms (was 5.6).
- Every BRDF of the C++ engine compensates the GGX lobe's lost multiple scattering (plan N1, OxidANT's `brdf.slang`):
  the specular term gains `1 + f0 (1 / E_ss - 1)` and the diffuse term takes `1 - E_spec(mu)` instead of `1 - F`, in
  the forward, deferred, ray-traced, punctual and path-traced shading alike. A white surface in a uniform sky returns
  that sky: the furnace goldens expect 1 within 0.01 where they expected the single-scatter albedo (0.671 for a white
  metal at roughness 0.7 head-on), the metal adds roughness 1 (single scatter 0.307), and the path-traced furnace rig
  goes back to roughness 0.5 (owner decision 2026-11-21) with bounds 0.994-1.005 (measured 0.9997; a furnace albedo of
  0.99 or 1.01 gives 0.9889 or 1.0106). `GoldenMetrics.hpp`'s quadrature is `white_single_scatter_albedo` and only
  logged. `EmissiveMaterialBrightensTheFrame` compares the emissive card with its own twin without emission (the
  metallic card it used brightened to 226 against the emissive 233), and `PathTracingHonorsTheUntexturedMetallicFactor`
  bounds the metal at 0.9 of its dielectric twin instead of 0.8 (measured 0.824; an unread metallicFactor gives 1).
  `Compare-RendererTimings.ps1`'s note on the Rust FXAA default follows the pin.
- A develop run finishes instead of being cancelled by a newer push (owner D9, 2026-11-21): 27 of the last 50 x64 runs
  had been cancelled, many after 70 to 92 minutes, and left their commits without a verdict. Runs of other refs still
  cancel.
- cppcheck is off by default (owner D10): the image carries no binary, so ON was skipped without a word.
- The exception-free filesystem rule moves from BuildIntegrity to the `throwing_filesystem_calls` pattern row of the
  new `quality-report.toml`, which the hub's lint gates bind with max = 0. The BuildIntegrity check could not fire for
  `create_directories(` or `directory_iterator(`, whose names contain "ec"; the row catches the one-argument throwing
  overloads, the iterator declaration and a bare `current_path()`, and `test-filesystem-pattern.sh` with a mutation
  recipe proves it.
- A glTF's default morph pose reaches the C++ renderer (plan B2): OxidANT's `load_flat` blends the node's `weights`,
  else the mesh's, into the vertices before world space, so `cube_morph.gltf` (mesh weight 1.0, no animation) draws
  lifted by its target here as in the Rust renderer, which keeps blending from the neutral pose itself.
  `GltfParseUnit.DefaultMorphWeightsArriveBakedIntoThePositions` reads the lifted cube through the bridge. OxidANT pin
  to `7951bd0`, on OxidANT develop's `a02dcce`.
- `GoldenRender.MultiPrimitiveGltfLoadsAsMultipleMeshes` checks its pixels: face-on to `two_primitives.gltf`, the left
  quad's mean radiance must be red-dominant and the right one's green-dominant (each channel over twice the others). The
  mesh count alone passed with the in-place upload's index re-base zeroed.
- VSync is on by default (plan X15, owner 2026-11-19), as the Rust renderer and the browser present: the swapchain
  takes Fifo, where it took Mailbox whenever the surface offered it. `GUIRendererSharedVars::vsync` is the choice, in
  the Renderer panel's new DISPLAY section and the Render menu; off takes Mailbox, else Immediate, else Fifo, and a
  toggle rebuilds the swapchain. The golden harness pins it off; `GoldenRender.VsyncTogglesBetweenFifoAndAnUncappedMode`
  turns it on and off again (lavapipe under Xvfb offers Immediate, Mailbox, Fifo and FifoRelaxed). The Rust renderer
  keeps its fixed Fifo and has no switch yet.

### Removed

- tinyobjloader (`third_party/TINY_OBJ_LOADER`, its licence row) and `ObjLoader` with it, `computeTangents`,
  `fillMissingFlatNormals`, `sliceMeshRange`, `addMeshesForRanges`, `isGltfModelPath`, `vertexTangentSuite`, the
  `obj_parsing_fuzz_test` target (OxidANT's `tests/obj_flat.rs` proptest fuzzes the reader now), `BM_ObjParse_*`,
  `BM_ObjLoaderParseCpu_Suzanne`, `BM_ComputeTangents` and `BM_FillMissingFlatNormals`, and `obj_parsing_fuzz_test`
  from `reusable-linux.yml`'s fuzz-seed loop, whose stale entry `BuildIntegrity.EveryRegisteredFuzzTargetRunsInCi`
  now fails as it did for the Windows lists. `ObjParseUnit` tests the OBJ mapping through `GltfLoader`;
  `BM_GltfLoaderParseCpu_SuzanneObj` times the bridged parse (5.99 ms against `ObjLoader`'s 8.68 on `linux-profile-clang`, aarch64 WSL, medians of five).
- 66 `GltfParseUnit` cases that tested OxidANT's parser rather than the mapping into `Vertex`, `MeshRange` and
  `ObjMaterial` (plan X5): each has its twin in OxidANT's `crates/assets/tests/flat.rs`, 18 of them new there.
  `gltfParseSuite.cpp` keeps the 18 cases the C++ side decides (the loader's views and moves, the parse result, the
  sampler enums, shininess, the lights and their packing, the UTF-8 path, the `mask_card` fixture the goldens read,
  the parity of the generated tangents with `computeTangents`), and `GltfFixtureRoundTrip.*` every fixture's mapping.
- The four `GltfTest` fixtures only those cases read: `mask_card_hc`, `uv_transform_rotation_card`,
  `uv_transform_slots_card` and `vertex_colored_quad`.
- `Resources/ShadersSlang/tests/brdf_test.slang` and `noise_test.slang` and their manifest rows (plan X3): OxidANT's
  vector kernels of the same names replace them, and this engine's build compiles them through the imported manifest.
- `skybox.slang`, the swapchain sky pass and its `sky` stage, post's sky rebuild under the clouds and its ACES inverse,
  and post's cube map and shared-set bindings.
- The loader-frame leak suppression of 1.6.0 (`leak:setup_loader_term_phys_devs` in `lsanSuppressions.cpp`): with the
  llvmpipe run on lavapipe alone no GPU test uses it (run 44784592908 on runner image 20261116.202.1 listed only
  `libX11.so` under "Suppressions used").

### Fixed

- The engine's own compiler warnings are gone, before they became errors: 36 under GCC (CI run 45719414600), 11 under
  clang (13 in Profile and Release) and the clang-cl ones. Constructor and setter parameters that shadowed members
  take an `in_` prefix; `App.cpp` stops redefining the GLM macros `VulkanEngineCore` already defines; useless casts
  and an implicit unsigned-to-float conversion go; `Mesh`'s object description names its `texture_offset`.
  `CommonGuiPanels.ixx` formats with `std::format_to_n`, since a fortified `snprintf` is a TU-local entity its inline
  functions may not expose (clang, Profile and Release). The TLAS instance's transform is built by
  `tlasInstanceTransform` (`TlasInstance.hpp`) instead of a `memcpy` into `vk::TransformMatrixKHR`, and `createTLAS`
  keeps the previous TLAS when a model's first mesh would pass `instanceCustomIndex`'s 24 bits, which the shaders
  would have read as another model's meshes; `TlasInstanceUnit` holds both. The engine reads its environment knobs
  through `environmentVariable` (`common/EnvironmentVariable.hpp`), `getenv_s` on Windows, whose CRT deprecates
  `getenv`; `EnvironmentVariableUnit` reads a 300-character value back whole.

- The Windows packages no longer ship googletest: its install rules put `include/gtest`, `include/gmock`, four
  `.lib`s, `lib/cmake/GTest` and `lib/pkgconfig` into the bundle, ZIP, MSI and NSIS of both arches (run 45176371019).
  `INSTALL_GTEST` is OFF, and `Build-Windows.ps1`'s *Bundle layout* step fails a bundle with `include/`,
  `lib/cmake/`, `lib/pkgconfig/` or a `.lib`, as `check-deb-layout.sh` fails a .deb. The Linux .deb, tar.gz and
  AppImage carried none of it.
- spdlog builds without LTO: GCC's LTO link of `GraphicsEngine` and `perfTestSuite` warned 8 times in its bundled
  fmt (`format.h:1209 -Wstringop-overflow=`, job 137728645504), which a SYSTEM include path cannot silence there.

- The Sun's colour holds [0, 1] for a typed value: the colour picker's RGB and HSV float fields took any number
  (ImGui's `ColorEdit3` has no clamp flag; only its hex field clamps), so -1 or 7 reached the light, and a saturation
  of 5 made green and blue negative. The Sun tab edits it through `studioColorEdit3`, which clamps each channel after
  a change. `StudioWidgetsUnit.AColourPickerHoldsItsRangeForATypedValue` opens the picker and types 0.25, -1 and 7
  into red and 5 into saturation; `BuildIntegrity.EditorColourEditsHoldTheirRange` fails an `ImGui::ColorEdit` or
  `ImGui::ColorPicker` call under `Src/` outside the widget.
- The Kompute playground's write-after-write hazard: `OpAlgoDispatch`'s own barrier makes `OpSyncDevice`'s copies
  visible to shader reads only, so the dispatch's storage write raced the copy into the output tensor (job
  136455950642). An `OpMemoryBarrier` from the copies' transfer writes to the compute shader's writes now sits between
  them. Kompute's `VK_EXT_debug_report` callback had logged the hazard at debug level without its `SYNC-HAZARD` id,
  so neither the test nor `run-ctest.sh`'s scan failed; the playground now registers its own callback on Kompute's
  instance and exits 1 on any validation warning or error.
- `retry-disk-refusal.yml` names its lanes as the glob patterns `workflow_run` reads: `[ci <lane>]` held characters a
  bracket may not, so every `workflow_run` event since 882d55de ended in a `startup_failure` of a workflow GitHub calls
  BuildFailed (run 45195400022 among 23), and the unescaped `+` of "build + test" matched no plus, so the x64 lane would
  never have been retried. Both are escaped now.
- A NaN or infinite shadow distance or split lambda takes the field's default in the cascade math, 60 and 0, as
  OxidANT's `sanitize` gives them (owner 2026-11-20): `CascadedShadowMapMath.cpp` fitted a NaN distance to the far
  plane and passed a NaN lambda through `std::clamp`, which also made +inf logarithmic.
  `CascadedShadowMapUnit.NonFiniteShadowDistanceTakesTheDefault` and `NonFiniteSplitLambdaTakesTheDefault`.
- An FXAA stage without its descriptor set or pipeline left the swapchain image unwritten and the GUI undrawn: post
  rendered into the intermediate, and FXAA returned early. `fxaaFilters` takes `FxaaStage::ready`, so post keeps the
  swapchain image then; `RenderModeUnit.FxaaFiltersRasterFramesOrEveryFrame` holds both.
- A double-click at frames slower than about 0.67 s (about 1.5 FPS): `Integration.LibraryDoubleClickLoadsTheRow`
  failed in the weekly riscv64 `raster` shard (run 44852183781). The editor sets ImGui's `MouseDoubleClickTime` every
  frame to 1.5 times the last two frames' time, since the down, up and down reach ImGui a frame each, but capped it at
  2 s, which two QEMU frames outlast. `gui/DoubleClickWindow.hpp`'s `doubleClickWindow` drops the cap (still at least
  0.3 s), and `DoubleClickWindowUnit.OutlastsTheTwoFramesBetweenThePressesAtAnyFrameRate` holds it. A test-side
  widening cannot work: the editor rewrites the value before every `NewFrame`.
- The GPU timings restart when new geometry arrives (the first load, a reload, `addModel`). The rolling averages and
  the `KATAGLYPHIS_GPU_TIMING_JSON` export held the about 240 sky-only frames a Debug run draws while Dinosaurs
  parses, against its six frames of the scene, so on llvmpipe Forward read 8-15 ms while the G-buffer, whose average
  starts at the mode switch, read 510-635 ms. Per frame of the scene both cost about half a second there (Forward
  525-545 ms, GBuffer 500-526 ms, DeferredLighting 11-16 ms), and a pipeline's first frame compiles it on llvmpipe
  (Forward 1070 ms, GBuffer 1181 ms, DeferredLighting 1356 ms once). The half second is ASan's: in the Profile build
  the passes cost 76, 66 and 10-11 ms, and ASan's runtime preloaded into it brings back the Debug numbers.
  `GoldenRender.GpuTimingJsonDumpIsWrittenAndSane`
  bounds the dump's frames by the frames drawn after the load. `gpu-timing-budgets.json`'s llvmpipe profile is
  re-derived from frames of the scene: Main 747.9 ms, Forward 741.2, Post 4.6, ShadowCascades 2066.6 (was 23.0, 22.3,
  5.7 and 35.9).
- Stale doc facts: the arm64 cross configurations, the Pester suites, the lint gates, the hub's `VULKAN_VERSION`, the
  local `cmake/` modules, the riscv64 shard counts and `Build-Windows-Container.ps1`'s parameter binding. The README's
  quick start builds in the CI image through `cmake-configure-build.sh`, which compiles the Slang shaders before the build.

## [1.6.0] - 2026-11-20

Every package (DEB, TGZ, AppImage, ZIP, MSI, NSIS, MSIX) now carries the original license texts of the shipped C/C++ libraries, Dear ImGui's fonts and the Rust crates the C++ bridge links, under `share/licenses/GraphicsEngine/`; the DEB gate and the MSIX check read them back.

Selected Windows MSIX builds now fail on packaging errors and verify the project and Sponza license texts in the finished artifact.

The installed Crytek Sponza scene now includes its full CC BY 3.0 license and a source notice.
The Linux DEB layout check now rejects a missing or altered project license.
The Windows MSIX uses the project logo instead of transparent placeholders.
The Windows GraphicsEngine executable embeds the project icon via the shared CMake helper.

### Added

- The settings drift test (plan B10 step 1): `SceneSettingsDrift.*` compares OxidANT's bridged
  `default_scene_settings`, `setting_ranges` and `sanitize` (`oxidant_bridge/settings.h`) field by field with
  `GUISceneSharedVars{}`, the editor's bounds and the engine's clamps (`clampCloudMarchSteps`,
  `clampCloudMeshScale`, `clampPcfRadius`, `shadowResolutionForIndex`). The editor's literal bounds became named
  constants beside `kMinShadowDistance` in `GUISceneSharedVars.ixx`, which `GUI.cpp` reads. The Sun is the one
  named difference, until BACKLOG "One set of defaults"; `BuildIntegrity.EveryGuiSceneVarIsComparedWithOxidantsSettingsOrExempt`
  makes a new scene var name its comparison or its reason.
- Cross-renderer parity (plan I5): `RendererParity.*` asserts `sanitizeViewportFraction`, `makeViewportRemap`,
  the projection `updateUniforms` builds and `makeGuiModelTransform` against OxidANT's `parity_viewport_remap`,
  `parity_lens` and `parity_model_transform` (`oxidant_bridge/parity.h`), Y flipped for Vulkan; and
  `FrustumUnit.ReachesEverySharedVerdictOxidantsFrustumReaches` reads the 24 verdicts of OxidANT's
  `crates/render_core/tests/vectors/frustum_verdicts.json`, which its Rust frustum test reads too.
- One glTF fixture set (plan X5): `OxidantFixtures/GltfFixtureRoundTrip.*` parses every glTF in OxidANT's
  `crates/assets/tests/assets` (morphs, skins, Basis, cameras, unlit, alpha) and checks that each reaches
  `Vertex`, `MeshRange` and `ObjMaterial` as the bridge returns it, the ranges tiling the arrays and every index
  re-based into its own range. `RepoFiles.hpp`'s `oxidantGltfFixture` finds them; the arm64 staging copies them
  and the frustum verdicts (`Arm64StagedShaderSources.Tests.ps1`).
- The bridge's crate graph is gated (plan X4): `cmake/CargoLicenses.cmake` passes the hub stager
  `--forbid-package` for wgpu, naga, winit, egui, tokio, gstreamer and ort, and `--max-runtime-packages 56`, the
  runtime packages measured on all five bridge targets; `BuildIntegrity.TheBridgeCrateGraphForbidsTheHeavyFamiliesAndHasABudget`.
- A skipped GPU test fails on Linux (plan X2): `run-ctest.sh --virtual-display` passes the hub's
  `--fail-on-skipped '^(GoldenRender|Integration)\.'`, so ctest's Skipped no longer counts as a pass; none of
  the 96 skipped on llvmpipe. The riscv64 GPU shards run their ctest through the hub's `ctest_run_main` with the
  same flag (`run-riscv64-tests.sh --gpu-ctest`, under Xvfb and the fp16 shim). `run-cargo-tests.sh` exports
  `KATAGLYPHIS_REQUIRE_GPU=1` and runs under Xvfb, as OxidANT's lane does.
  `BuildIntegrity.LinuxGpuRunsFailOnASkippedGpuTest` and `LinuxGpuRunsRequireTheGpuBeforeTheirVirtualDisplay`
  hold all three scripts to it.
- A second glTF parser behind `KATAGLYPHIS_GLTF_LOADER=rust`: OxidANT's loader, the WebGPU renderer's, called over
  the cxx bridge (`load_gltf_flat`) and copied into `GltfLoader`'s arrays by `scene/GltfLoaderRust.cpp`, so
  `adoptParsed`, `uploadParsed` and `AsyncModelParse` are unchanged. cgltf stays the default.
  `GltfLoaderDiff.*` parses every `GltfTest` fixture and every fetched glTF scene with both parsers and fails on
  any field that differs. The bridge's namespace is `kataglyphis::oxidant`.
- The Rust glTF loader is the default (owner decision 2026-11-18): `GltfLoader::parseCpu` runs OxidANT's
  parser unless `KATAGLYPHIS_GLTF_LOADER=cgltf`. cgltf stays for one round of every lane, then goes.
- `BM_GltfLoaderParser_CubeTextured` and `BM_GltfLoaderParser_Colosseum` time both glTF parsers on the same
  file. On aarch64 WSL the Rust parser takes `Colosseum-gltf` in 394 ms against cgltf's 481 ms (medians of
  eight), and steadier; the Colosseum row skips when the scene is not fetched.
- OxidANT moves to `0b79367`: the WebGPU renderer gets raster shadows for point and spot lights at parity with
  this engine's (four 512 px cubes, the same slots, depth range, face order and PCF), as layers of one 2D depth
  array so a WebGPU compatibility device samples them too.
- The skybox is Poly Haven's CC0 `kloofendal_43d_clear_puresky` by Greg Zaal, replacing the DOOM2016 faces,
  which carried no licence. It is an AssetANT release (`kloofendal_43d_clear_puresky-v1`, six 512 px faces, 0.5 MiB)
  that `Resources/skyboxes.lock` pins and every fetch extracts into `Resources/Textures/Skybox`; the packages install
  it with its `ATTRIBUTION.txt` and `LICENSES/`, and `share/licenses/` carries `CC0-1.0.txt` and its NOTICE.
  OxidANT moves to the matching rename (`SKYBOX_FACES`, `SKYBOX_DIR`).
- Without skybox faces (`-DKATAGLYPHIS_FETCH_ASSETS=OFF`, a failed fetch, a broken face) the engine bakes
  OxidANT's procedural sky into the cube map (`sky_model.slang`'s zenith-horizon-ground gradient,
  `scene/sky_box/AnalyticSky.hpp`) and logs a warning, where it drew black; the sky pass, the cloud composite,
  the cloud ambient and the path tracer's bounces all see it (owner decision 2026-11-18).
  `KATAGLYPHIS_SKYBOX_DIR` loads the six faces from another folder. `GoldenRender.WithoutSkyboxFacesTheSkyIsTheAnalyticGradient`
  and `BuildIntegrity.AnalyticSkyMatchesOxidantsSkyModel` hold both.
- The docs site's WebGPU demo shows the same sky: `docs-build-web.sh` stages the faces and their CC0 notice in
  `webgpu-demo/kloofendal_43d_clear_puresky/`, which OxidANT's demo fetches beside the page (owner decision
  2026-11-18, OxidANT `4417f31`); an unfetchable archive keeps its procedural sky with a warning.
- OxidANT moves to `0b9e638`: its glTF loader rejects accessors that made gltf 1.4.1 panic (a POSITION naming
  a missing accessor, a format its semantic does not allow, no elements, a range past its view). Each one, opened
  from the model picker, aborted the engine through the bridge. A proptest over mutated glTF files, which found them,
  replaces the cgltf fuzz target (`a_mutated_file_is_rejected_or_flattens_consistently` in OxidANT's
  `crates/assets/tests/flat.rs`).
- OxidANT moves to `398021a`. Its C++ bridge is a file per area (`gltf.rs`, `diagnostics.rs`; namespaces
  `kataglyphis::oxidant::gltf` and `::diagnostics`), returns errors, panics and log records as values, and drops
  the `rusty_cxxbridge_integer` probe. Its loader keeps only the vertices a primitive's indices use (primitives on
  one accessor each carried, and bounded, the whole of it), gives equal samplers one texture slot, reads the
  document, its buffers and its images as regular files only, a buffer inside the document's directory, and hands
  over the first directional light as the Sun. Its WebGPU ray-traced mode lights every punctual light, as this
  engine's closest-hit shader has since `e43eb33e`, and `march_clouds` loses its seven-argument overload, which
  leaves `sky_model.slang` to WebGPU alone. `GltfParseUnit.PrimitivesSharingAnAccessorEachKeepOnlyTheCornersTheyDraw`
  and `GltfParseUnit.EqualSamplersShareATextureSlotWhateverTheirIndex` hold this engine to the compaction and the
  slot key (against the old loader: 1000 vertices a mesh instead of 3, four slots instead of two).
- Raster shadows for punctual lights in the C++ renderer: the first four point and spot lights get a
  512 px depth cube each (one cube-array image, set 0's `PUNCTUAL_SHADOW_MAP_BINDING`), redrawn
  every frame by a new `punctual_shadows` stage, one six-view multiview pass per light through the
  cascades' caster shader, alpha test included. Forward and deferred shadow those lights with five
  2x2-PCF taps and a normal and light offset of a texel against acne; directional punctual lights and
  the lights past the fourth stay unshadowed, and ray and path tracing keep their shadow rays. A
  light without a range gets its far plane from the scene's bounds. The shadows inspector's Light
  shadows switch turns them off; the pass is timed as `PunctualShadows`, optional to
  `Compare-RendererTimings.ps1`. The GPU timing pool keeps five spare queries, as lavapipe writes a
  timestamp after a multiview pass to one query per view. A device without `imageCubeArray` is now
  rejected at selection, with the reason logged, as one without dynamic rendering is.
  `GoldenRender.PunctualLightShadowsTheCardOntoThePlane{InForward,InDeferred}`, `PunctualShadowUnit.*`.
- Punctual lights in the C++ renderer: `KHR_lights_punctual` point, spot and directional lights,
  read on every visited node (mesh-less ones too) and placed by their model's matrix, reach the
  shaders as set 0's `PUNCTUAL_LIGHTS_BINDING` (a count row, then OxidANT's four rows per light)
  and shade through OxidANT's shared `punctual_light.slang`. Forward and deferred add them
  unshadowed, as OxidANT's raster passes do; the closest-hit shader traces a shadow ray per light
  and the path tracer samples one light per bounce. `GoldenRender.PunctualLightsPoolOnThePlane*`
  (one per mode, on OxidANT's `point_light.gltf`) and `GltfParseUnit.ReadsPunctualLightsPosedByTheirNodes`.
- Half-resolution C++ clouds, OxidANT's switch: the sky inspector's Half resolution (on by
  default since 2026-11-16, as OxidANT's) marches a half-size target, each texel to the nearest depth of its 2x2
  pixels, and a new `cloud_upsample` stage fills the full-size one from its four nearest texels,
  weighted by OxidANT's shared `cloud_upsample_depth_weight`. The upsample is timed as
  `CloudUpsample`, optional to `Compare-RendererTimings.ps1`. On aarch64 llvmpipe the clouds cost 41 ms
  instead of 100 (25 the march, 16 the upsample) and stay within 0.013 levels on average, with no
  cloud on the geometry in front. `GoldenRender.HalfResolutionCloudsKeepOffTheSlabAndCloseToTheFullMarch`.
- `BM_RecordCommandsForward`, `...Deferred`, `...Raytracing` and `...PathTracing` time
  `record_commands` on the golden scene and camera, recording image 0 without submitting it.
  Without a display or Vulkan device (every CI lane) they report skipped, not an error; without
  hardware ray tracing the traced two skip.
- Wind for the C++ clouds: the sky inspector's Wind row (units per second, default 4, 0, 1.5 as
  OxidANT's) drifts the noise through the box by velocity times the app's time, wrapped in double
  to the 256-unit noise period, in `cloudLightMarch.yzw`. Tests leave the time at 0, where nothing
  moves. `GoldenRender.CloudWindMovesTheNoiseAndRepeatsWithItsPeriod`.
- `scripts/windows/Test-GpuTimingBudget.ps1` checks a GPU timing dump against a host's
  per-pass budgets in `Test/perf/baselines/gpu-timing-budgets.json`, in milliseconds and as a
  share of the frame. Local only: CI never gates on timings.
- Three goldens that say where a shadow lands and what post does with a texel.
  `ShadowFootprintMatchesTheAnalyticCaster` predicts the shadow rig's footprint per pixel by ray
  casting (two light tilts, one camera per cascade, the model moved and turned) and asks for 97 %
  agreement away from the edges; `WidestPcfLeavesLitGroundLit` keeps lit ground lit at the widest
  PCF radius; `PostEncodesEachHdrTexelThroughAcesAndSrgb` checks every opaque texel of one frame
  against ACES and sRGB of the HDR texel post read.
- Benchmarks for the engine's CPU half of a model load (`ObjLoader::parseCpu` on Suzanne,
  `GltfLoader::parseCpu` on the textured cube) and of an upload (`sliceMeshRange` plus the
  staging copy at 64, 4096 and 65536 quads). `BM_ObjParse_*` and `BM_GltfParse_*` now time the
  engine's own tinyobj and cgltf builds.

- glTF `alphaMode` `BLEND` composites in forward and deferred: BLEND meshes leave the opaque
  draws and are drawn last, farthest first by distance to their bounds' centre, alpha-blended
  with depth test on and depth writes off; deferred shades them forward after the lighting pass,
  as the Rust renderer does. Ray and path tracing still render BLEND opaque. Over the sky, post
  composites a BLEND surface at its coverage.
  `GoldenRender.BlendCardsCompositeInDepthOrderFromBothSides` checks two half-transparent cards
  over an opaque one from both sides, in both raster modes.
- glTF `TEXCOORD_1`: the vertex layout carries a second UV set (attribute location 5), the glTF
  loader reads it (TEXCOORD_0 is copied where a primitive has none, and always for OBJ), and each
  texture slot samples the set its `texCoord` names, `KHR_texture_transform`'s `texCoord`
  override included, in forward, deferred, ray and path tracing and the shadow pass. Generated
  tangents follow the normal texture's set.
  `GoldenRender.EmissiveOnTexCoord1FollowsTheSecondUvSetInEveryMode` checks an emissive texture
  on each set in all four modes.
- `GoldenRender.TracedSecondModelResolvesItsOwnMeshAndTextures` proves the ray and path tracers'
  per-model object index and texture offset: a second cube must show its own checker after a
  two-mesh first model whose texture is grey.
- `GoldenRender.TracedFramesFollowTheRasterModeAndTheSwapchain`: a ray-traced frame is unchanged
  by a switch to deferred mode and by a swapchain recreation.
- A docked editor replaces the floating ImGui window: menu bar with a renderer switch, scene
  outliner, a model library grouped by folder, an inspector per object (Model, Sun, Camera, Sky,
  Renderer), a profiler with frame-time and GPU pass graphs, and a status bar. A graphite theme
  follows the monitor's scale, F1 hides the editor, and the camera centres on the part of the
  window the docks leave free. A library click only picks a model; a double-click, Enter or Load
  opens it, since a load stalls the GPU and replaces the scene. A focused panel no longer swallows
  WASD; Esc first leaves the panel, then quits. The app window opens at 1600x900, scaled to the
  monitor.
- `BuildIntegrity.CppCloudsMarchThroughTheSharedModule` fails on a local copy of the cloud math;
  the cloud gates read `volumetric_clouds.slang`, the reachable-function gate follows imports of a
  module beside its importer (`forward/forward_lighting.slang`, `tracer/`), and the unused-import
  gate counts a module's constants as uses.
- Every test executable links the hub's crash handler (`kataglyphis_add_crash_dump`). The ARM64
  lavapipe job sets `KATAGLYPHIS_CRASH_DUMP_DIR` instead of WER `LocalDumps`, which the runner
  never wrote, and uploads the minidump with `commitTestSuite.exe` and its PDB (#97).
- Verify the Renovate wrapper and shared config in CI without applying updates.
- Shared CI quality reports, Ruff/ty analysis, PowerShell lint and complexity reporting,
  and a manual Python refactor preview. Generated reports stay under ignored `logs/`.
- Input-level tests for the editor's main flows (`editorInputSuite.cpp`): mouse and key events
  through the window's GLFW callbacks, one transition per frame, with each control found by
  ImGui's own hit test (`ImGuiInputDriver.hpp`). A library click picks without loading and Enter
  loads the pick; a double-click loads the row; the outliner's Renderer row opens its tab, whose
  culling switch reaches the renderer; View > Inspector closes the dock and an outliner row
  reopens it; the outliner's eye toggles the skybox; F1 hides and restores the editor.

### Fixed

- The llvmpipe GPU run loads lavapipe only: `run-ctest.sh --virtual-display` sets
  `VK_LOADER_DRIVERS_SELECT='*lvp*'` unless the caller names an ICD. On GitHub's `ubuntu-26.04` runner image
  20261116.202.1 another ICD found a DRM node and leaked a block and its threads' memory while the loader
  enumerated devices, which failed every x64 clang GPU test under LeakSanitizer (runs 44753690114,
  44761639606, 44770349057). `lsanSuppressions.cpp` also names the loader frame
  (`leak:setup_loader_term_phys_devs`) for the direct block.
- The cgltf `GltfLoader` gives a primitive without `NORMAL` a vertex per triangle corner, as glTF's flat
  normals need; a corner shared by two faces kept only the last face's normal. Normals and generated tangents are
  now finished in the mesh's space and then baked, as the Rust loader does, and a zero or non-finite authored
  `TANGENT` is replaced by a perpendicular instead of normalizing to NaN (3605 vertices of `Colosseum-gltf`).
- `BM_RecordCommands*` skip, instead of failing the perf gate, where they cannot draw: on
  `windows-11-arm`, whose Vulkan loader finds no driver (instance creation aborted the suite), and
  in the Windows container, where llvmpipe acquires no swapchain image (every mode reported
  `error_occurred`, run 43987654040). The site publish gets 90 minutes: the demo's 61 MB
  `Colosseum-web.glb` never finished in 30, so the site had not published since 2026-11-15.
- The C++ clouds are lit by the sky the engine draws: the DOOM2016 cube map's mean radiance over
  each hemisphere (sRGB-decoded and untonemapped, as the sky pass shows it, computed once per
  load from at most 64 texels per face edge), or the untonemapped navy with the skybox off,
  through the `SceneUBO`'s new `cloudAmbientTop`/`cloudAmbientBottom`. They were lit by OxidANT's
  analytic sky, a bright blue-grey under either. `GoldenRender.CloudsAreLitByTheSkyTheyDraw`.
- Shutting down after a lost device no longer releases the scene's and the editor's GPU
  resources on a destroyed VMA allocator: `App::run` skipped their cleanup on a lost device, the
  renderer then destroyed the allocator and the device under them, and a Debug build aborted in
  VMA ("Some allocations were not freed"). Every resource holds the device, which holds the
  instance and owns the window surface, so the device goes with its last user whatever the
  order; `App::run` tears down by scope alone, the renderer first, which drains the GPU, and has
  no device-lost branch. `VulkanRenderer::simulateDeviceLossForTesting()` makes every later
  fence wait report `VK_ERROR_DEVICE_LOST`;
  `Integration.SimulatedDeviceLossEndsTheRunAsAFailureAndTearsDownCleanly` and
  `Integration.TeardownAfterACleanRunReleasesTheDeviceAfterItsLastUser` tear down in
  `App::run`'s order and check when the device and the instance go.
- A model placed with a mirroring transform (a negative scale) renders right side out in the
  forward and deferred rasterizers, which cull it by its reversed winding now, and its normal map
  keeps its relief in every mode, since the bitangent follows the mirror.
- The cloud box is the axis-aligned box the inspector describes: Offset moves it with its
  clouds, and Scale and Density set its extent. It was a sheared slab that Offset could not
  move, because Slang fills a `float4x4(1.0)` with ones instead of making an identity.
- Clouds stop at the scene: geometry in front of the cloud box hides it, in raster, ray-traced
  and path-traced frames alike. Over the sky they composite in linear HDR before the tonemap,
  as over geometry, instead of being darkened by their alpha a second time after it.
- The path tracer honours a material's metallic factor without a metallic-roughness texture, and
  reflects through raster's GGX lobe, importance-sampled from the visible normals and weighted
  against the diffuse lobe by one-sample MIS: metals, and glTF materials at the default
  `metallicFactor` 1, are no longer black there. An unlit material ends its path at its albedo
  before metallic can darken it.
- Clouds in front of an unlit surface no longer vanish in ray-traced frames: the closest-hit
  shader recorded no hit distance for an unlit hit.
- On a double-sided back face a normal map's whole tangent frame flips, in all four shading
  paths; flipping only the normal mirrored the map's relief along the tangent.
- Ray- and path-traced hits take their front or back side from the triangle's winding, as raster
  does, not from the interpolated vertex normal, and a path-traced bounce that would leave
  through the triangle ends the path: near a smooth low-poly silhouette the vertex normal can
  face away from the camera while the triangle faces it.
- A metallic-roughness texel with a green channel of 0 no longer undoes the 0.045 roughness
  floor; in the path tracer the GGX density was 0/0 there.
- The path tracer traces its extra per-pixel ray for the clouds' depth only while clouds are on.
- Every write to an HDR target clamps radiance below fp16's maximum (65000, as OxidANT), so a
  strong emitter or a sharp highlight can no longer store +Inf and tonemap to a black NaN.
- `run-ctest.sh --virtual-display` and the riscv64 GPU shards start Xvfb with `-noreset`: a
  golden's GLFW probe left the server without clients, and a window opened during its reset
  found no display, failing one random GPU test now and then.
- In the editor, pressing Raster cancels a ray- or path-tracing pick that waits for a model,
  and a model the library does not list (an absolute `KATAGLYPHIS_MODEL_OVERRIDE`) keeps its
  name and its transform controls.
- The model library marks the model the scene actually loaded, also with
  `KATAGLYPHIS_MODEL_OVERRIDE` or when the default scene is missing, and a load resets the
  inspector's position and rotation to the identity the model is placed at.
- Ray- and path-traced frames skip the unused shadow-cascade pass, so the profiler no longer
  times one there, and the editor shows raster while ray or path tracing waits for a model.
- Root the locked formatter wiring check's `-ScriptPath` in the Windows Pester job; the hub harness resolved the relative path against itself and failed before any suite ran.
- Load ANTfrastructure's `CPackCommon` at the top level: first included from `Src/`, its include guard left the Linux closure's script paths empty, and every CPack package failed with `bash: : No such file or directory`.
- Format `cmake/SponzaLicenses.cmake` as the pinned cmake-format expects, which the Linux lane's format check rejected.
- Install the Windows CMake formatter from ANTfrastructure's locked uv tool project.
- Install the documentation environment from a Renovate-managed `uv.lock` through the shared uv helper.
- Reuse ANTfrastructure's test-directory fixture for PowerShell performance-baseline tests
  while keeping suite-scoped cleanup.
- Keep per-test ARM64 lavapipe stdout, stderr and gtest JSON in ignored `logs/` and upload them on
  failure; report the child exit code and JSON state so intermittent crashes can be diagnosed.
  Fail the evidence upload when its files are missing, so a failed test cannot lose its diagnostics silently.
- Run PowerShell lint through ANTfrastructure's reusable workflow and bounded pinned-module installer.
- Write the staged WGSL provenance fixture in binary mode so its explicit CRLF/LF samples keep
  the same bytes on Windows and the mutation assertions test source differences.
- Refresh the commit-suite count after the two ARM provenance tests and pin the
  Hub preflight repair.
- Replace the ARM GPU job's cross-checkout shader mtime false positive with a required
  generated-WGSL and source-provenance check; keep the local mtime guard and upload a crash
  dump only after a real crash created one.
- Reuse ANTfrastructure's Windows build config and source-copy test helpers while keeping
  this repo's path validation, shader fixture and mutation assertions.
- Share C++ and Rust pixel structure verdicts while preserving each renderer's messages,
  thresholds and failure status; test both paths with generated frames.
- Stage local and OxidANT-owned Slang sources beside ARM64 test binaries so native source checks
  resolve `rasterizer/rasterizer.slang` and `forward/forward.slang` from the downloaded artifact.
- Give the local cloud-volume shader a distinct module name so the dual-target
  noise test imports OxidANT's shared `snoise`/`fbm` module; update its SPIR-V
  path and structural tests.
- Limit Windows x64 and arm64 container checkouts to direct submodules; nested documentation
  submodules formed a cycle before either build could start.
- Use ANTfrastructure's CMake argument builder for Windows Release packaging, keeping the
  package target and parallel build setting while removing the copied argument logic.
- Annotate the shared Slang source-root array consumed by the hub driver so
  ShellCheck's warning ratchet retains its existing baseline after the migration.
- **The WebGPU demo builds from a CRLF checkout, and a lock without its version stops the docs
  build** (2026-10-20). `docs-build-web.sh` matched `name = "wasm-bindgen"` up to the line's end,
  which a Windows checkout's `\r` never reaches, so it found no version and skipped the demo without
  a word. `wasm_bindgen_lock_version` strips `\r` first; a `Cargo.lock` without a wasm-bindgen
  version, or no `Cargo.lock`, fails the script with `No wasm-bindgen version in
  third_party/OxidANT/Cargo.lock`. `scripts/linux/tests/test-docs-build-web.sh` runs the script
  against LF, CRLF, pin-less and missing locks in `linux-x64.yml`'s bare-runner job, now *Script
  suites*: 14 assertions, 9 of which fail on the old script. In `:latest` the old script skipped the
  demo on a CRLF copy (exit 0); the new one built it there and on the LF checkout (wasm-bindgen 0.2.129).
- **The docs site's WebGPU demo draws again** (2026-10-20). Chrome refused the Rust renderer's
  forward pipeline layout (`bindGroupLayoutCount (5) is larger than the maximum allowed (4)`) and its
  tonemap shader (`'@location(0)' appears multiple times`), so the canvas stayed empty.
  `forward/forward.slang` binds the tile light grid and its indices in set 3 beside the punctual
  lights (bindings 1 and 2), not in set 4. `tonemap/tonemap.slang`'s `vs_main` returns
  `FullscreenVsOut` itself: copied into a local struct, Slang emitted `FullscreenVsOut` as a plain
  struct with `SV_Position` at `@location(0)`, which naga accepts and Tint does not.
  `third_party/OxidANT` moves to 0e3f2dc, which carries the regenerated WGSL (slangc 2026.17
  reproduces the other eight files byte for byte), the one group-3 bind group, WebGPU's default
  limits on native and the demo's "PBR textures" scene loading from memory.
- **The Windows builds link again with OxidANT 20a03fb** (2026-10-19). Its ESP32 bridge enumerates COM
  ports through `serialport`, which calls SetupAPI and CfgMgr32; corrosion links only the Rust standard
  library's system libraries, so `GraphicsEngine.exe` failed with ten undefined `SetupDi*`/`CM_*`
  symbols on x64 and arm64. `Src/CMakeLists.txt` adds `setupapi` and `cfgmgr32` to the crate's list.
- **The engine draws on a Raspberry Pi 5** (2026-10-18). Its two fullscreen vertex shaders (`post`,
  `deferred`'s lighting pass) read `SV_VertexID`, which Slang lowers to `gl_VertexIndex -
  gl_BaseVertex`; `gl_BaseVertex` needs draw parameters, and Mesa's v3dv aborted at pipeline creation
  (`Unknown intrinsic ... load_first_vertex`, exit 134). They read `SV_VulkanVertexID` now, the same
  index for their `draw(3, 1, 0, 0)`. The 1.5.2 arm64 package with the two recompiled shaders renders
  on the test Pi's desktop (Debian 13, v3dv).
- **The `.deb` puts the app in the desktop's menu, and ships no GLFW development files** (2026-10-18).
  The desktop entry, the AppStream file and the icons were installed to a relative `usr/share/`, which
  the `.deb`'s `/usr` prefix made `/usr/usr/share/...`, where no desktop looks; they go to `share/`
  now, so the `.deb` has them in `/usr/share/` and CPack's AppImage still finds the entry by name.
  GLFW's install rules put its headers, `libglfw3.a`, its CMake package and `glfw3.pc` into every
  package (`/usr/include/GLFW`, `/usr/lib` in the `.deb`, a clash with `libglfw3-dev`);
  `GLFW_INSTALL` is off, the engine links it statically. `scripts/linux/check-deb-layout.sh` reads
  every lane's `.deb` after packaging (it fails on the 1.5.2 one with all four faults), and its
  synthetic-deb suite runs with Linux x64.
- A shader reload (F5) restarts the path tracer's running mean, as OxidANT's does: the reloaded kernel's
  samples were averaged into the old kernel's mean. The editor's PATH TRACING section shows the mean's
  samples per pixel ("Accumulated", from the new `RendererFeedback::pathTracingAccumulatedFrames`).
  `GoldenRender.ShaderHotReloadRestartsThePathTracedMean`.
- The frame clock is a double with an injectable `frame_delta`, like OxidANT's `FrameClock::tick_at`: a float
  clock rounded the camera's frame delta to 15.6 ms after 36 hours of uptime and to 0.125 s after 12 days. A NaN
  delta becomes 0, and a non-finite light direction or GUI model transform field falls back as in Rust.
  `FrameInputUnit.TwelveDaysOfUptimeStillGiveEqualFrameDeltas` and its NaN, light and transform twins.
- glTF's bare `NEAREST` and `LINEAR` min filters read the base level only (a nearest mip, the LOD clamped to
  [0, 0.25], no anisotropy), as OxidANT does; C++ minified them through the whole mip chain.
  `GoldenRender.AMipmaplessMinFilterSamplesOnlyTheBaseLevel`, `GltfParseUnit.MipmaplessMinFiltersReadTheBaseLevelOnly`.
- A texture larger than the device's `maxImageDimension2D`, or a skybox face larger than `maxImageDimensionCube`,
  is halved on the CPU (a 2x2 box, sRGB averaged in linear space) until it fits, with a warning, as OxidANT
  starts at the first level that fits; `vmaCreateImage` failed and `vkCheck` aborted the engine. A model under
  `Resources/Models` or `KATAGLYPHIS_SKYBOX_DIR` reached it. `TextureLoadUnit.*`, `SkyBoxUnit.FacesPastTheCubeLimitAreHalvedUntilTheyFit`,
  and `BuildIntegrity.OversizedTexturesAreFittedBeforeTheirImageIsCreated` for the two call sites.
- Six equal but non-square skybox faces fall back to the analytic sky; they made a cube-compatible image with
  width != height, which Vulkan forbids. `SkyBoxUnit.RejectsSixEqualNonSquareFaces`.
- Every material texture index goes through `NonUniformResourceIndex`, and the device enables
  `shaderSampledImageArrayDynamicIndexing` where it is offered: a multi-material OBJ shape, a ray hit and a path
  bounce index the arrays per invocation, which is undefined without the decoration.
  `BuildIntegrity.EveryMaterialTextureIndexIsNonUniform`, `BuildIntegrity.TheDeviceRequestsSampledImageArrayDynamicIndexing`.
- The furnace goldens' oracle floors the GGX roughness at 0.045 and guards `d * d` at 1e-20, as `brdf.slang`
  does; its 1e-6 guard on `PI * d * d` clipped every peak below a roughness of 0.154 (a white metal at 0.12
  integrated to 0.60 instead of 1.00). It integrates the GGX lobe over half vectors uniform in the lobe's CDF:
  its 320-step grid uniform in angle could not resolve a narrow lobe either, and gave a white metal 0.73 instead of
  0.97 at roughness 0.12 and mu 0.3, and 0.03 to 1.16 instead of about 1 at the floor. Latent, since the goldens
  use 0.25 to 0.7, where the two agree within 1e-4. It moved to `GoldenMetrics.hpp`; `GoldenMetrics.FurnaceOracle*`,
  `BuildIntegrity.FurnaceOracleUsesBrdfSlangsConstants`.
- A glTF's first directional light is the Sun, OxidANT's rule (owner decision 2026-11-18): the load publishes its
  direction and colour (`RendererFeedback::publishedSun`), `applyRendererFeedback` gives them to the editor's Sun,
  whose radiance stays the editor's, and it no longer reaches the punctual-light rows. The Colosseum's 4098 lx sun
  was shaded there as a second, unattenuated sun in forward and deferred and a second, shadowed one in the tracers.
  `GoldenRender.AGltfDirectionalLightBecomesTheSunInsteadOfAPunctualLight` on the new `GltfTest/directional_light.gltf`,
  `GltfParseUnit.TheFirstDirectionalLightIsTheSunNotAPunctualLight`, `RenderSettingsUnit.*Sun*`.
- A glTF loader panic comes back as a failed parse in Release and Profile too, as in Debug: their builds link the
  bridge with OxidANT's `bridge` cargo profile (release, `panic = "unwind"`; owner decision 2026-11-18), selected
  through Corrosion's `INTERFACE_CORROSION_CARGO_PROFILE`. Under the release profile's abort `guarded()` caught
  nothing, and a malformed file from the model picker ended the engine. `BuildIntegrity.NonDebugBuildsLinkTheBridgeWithAPanicThatUnwinds`.
- A model path with an umlaut loads on Windows: the bridge gets the path's UTF-8 bytes (`Shared::utf8PathBytes`),
  where it got the ANSI code page's and rejected them as not UTF-8. `GltfParseUnit.ParsesAModelUnderADirectoryWithAnUmlaut`.
- The Rust loader's warnings (dropped triangles, skipped primitives, unreadable images) reach the engine's log:
  `logOxidantRecords` drains the records OxidANT keeps per thread into spdlog after each bridged call, on the
  calling thread. `RustBridgeUnit.ALoaderWarningReachesSpdlogAndLeavesNothingBehind`, `RustBridgeUnit.AWorkerThreadLogsItsOwnLoaderWarnings`.

### Changed

- The bridge review's rules (owner decisions 2026-11-19 and 2026-11-20), with OxidANT `a7c4ebe`: OxidANT's
  frustum and draw cull take the engine's culling rules (an inverted or NaN box is visible, the planes are
  normalised with the 1e-4 margin, a plane without a normal is skipped), and `frustum_verdicts.json` gains the cases
  the two used to decide differently, 30 in all; `FrustumUnit.ReachesEverySharedVerdictOxidantsFrustumReaches` reads
  its new `matrix` frusta. `sanitize` holds every cloud field to the editor's bounds and puts a NaN or infinite
  cloud or shadow value back to its default (the shadow Strength became 1.0 before, not 0.65), which
  `SceneSettingsDrift.SanitizeHoldsEveryFloatToTheEditorsBoundsAndANonFiniteOneToItsDefault` checks against
  `GUISceneSharedVars{}`; both renderers' packing stays lenient, the step counts and the Scale and Density floors
  alone, since goldens on both sides march Density above the editor's top of 1. `default_scene_settings()` carries
  OxidANT's Sun, compared with the engine's as the named difference until BACKLOG "One set of defaults". An empty
  frame has aspect 1 in both renderers: `viewportAspectRatio` returns 1 for a zero width too (it returned 0, an
  infinite projection), and `RendererParity.LensMatchesOxidantsWithRowOneNegated` adds 1600x0, 0x768 and 0x0. An
  empty `KATAGLYPHIS_MIKKTSPACE_TANGENTS` counts as unset in the engine, as in OxidANT's viewer; it turned
  MikkTSpace on.
- OxidANT moves to `d44af00` (`kataglyphis_render_core`, the settings and parity bridges, load options, the glTF
  fixtures in `kataglyphis_assets`, images confined to the glTF file's folder and decoded from their bytes, the
  bridged crates without unsafe code or explicit panics, tests that run without the source tree on the arm64
  device) and ANTfrastructure to `092a1e20` (the stager's `--forbid-package` and `--max-runtime-packages`,
  `ctest-run.sh`'s `--fail-on-skipped` and its 1500 s default per-test timeout).
  `corrosion_add_cxxbridge` lists `settings.rs` and `parity.rs`.
- The glTF loader reads no environment (plan X14): `GltfLoadOptions` reaches OxidANT's `load_gltf_flat_with`
  through `GltfLoader::parseCpu`, `loadModel`, `AsyncModelParse::start` and `Scene`, and `App::run` reads
  `KATAGLYPHIS_MIKKTSPACE_TANGENTS` once (`gltfLoadOptionsFromEnvironment`). Tests ask for MikkTSpace through the
  options; `BuildIntegrity.TheMikkTSpaceVariableIsReadOnlyAtTheEngineStart`.
- The cloud wind drag spans ±100 per axis, as OxidANT's (owner 2026-11-19; was ±50).
- `Resources/Models/GltfTest/cube.glb` and `point_light.gltf`, byte-identical copies of OxidANT's fixtures, are
  gone; the tests read OxidANT's. `cube_textured.gltf` stays, because the editor library lists it and two
  goldens reload it through the library; `BuildIntegrity.GltfTestHoldsNoCopyOfOxidantsFixturesButTheLibrarysCheckerCube`
  keeps it byte-identical and refuses any other copy.
- `GltfLoader` keeps OxidANT's `GltfModel` alive through an untyped `std::shared_ptr` and uploads from
  views of it instead of a second copy (plan I13): `getVertices()`, `getIndices()` and `getMaterialIndices()` are
  `std::span`s over the bridge's `rust::Vec`s, `getTextureImages()` spans over the encoded images, which
  `Texture::createFromMemory` reads in place, and `addMeshesForRangesInPlace` stages each primitive straight from
  the parse, `Mesh` re-basing its indices into the staging memory (`rebaseIndices`, through
  `VulkanBufferManager::createBufferAndUploadOnDevice`'s fill callback). The OBJ upload keeps `sliceMeshRange`.
  On aarch64 WSL (`linux-profile-clang`) parsing `Colosseum-gltf` (`BM_GltfLoaderParseCpu_Colosseum`)
  peaks at 755 MiB resident instead of 1013 (getrusage's max RSS), its time within the run-to-run noise
  (medians 531-756 ms before, 559-736 after), and `BM_UploadCpuHalf/65536`, now the in-place staging, takes
  1.34 ms instead of 2.03 (14.3 against 9.4 GiB/s). A moved-from loader reads as unparsed, as after `adoptParsed`,
  instead of keeping views into the parse it gave away. `GltfParseUnit.LoadersShareTheBridgeArraysInsteadOfCopyingThem`,
  `GltfParseUnit.AMovedFromLoaderReadsAsUnparsed`, `BuildIntegrity.GltfLoaderUploadsTheBridgeArraysWithoutACopy`,
  `MeshRangeSlice.*`.
- One GPU-timing taxonomy with the Rust renderer (plan I5): `Main` now times, nested inside it, `Forward`,
  `GBuffer` and `DeferredLighting` (stamped around the G-buffer pass through `DeferredRasterizer::recordCommands`'
  new `afterGeometryPass` hook), `RayTrace` or `PathTrace`, the Rust `TimedPass` names, listed indented under Main
  in the profiler. The `KATAGLYPHIS_GPU_TIMING_JSON` dump names each nested pass's parent under `nested_in`, which
  `Test-GpuTimingBudget.ps1` leaves out of the frame a share divides by; `Compare-RendererTimings.ps1` requires
  `Forward` of the forward run. The profiler averages over 32 frames, as Rust does (was 30), and the stamps go
  through `writeTimestamp2` in `GpuTimingSubsystem::beginFrame`/`writeTimestamp`/`endFrame`.
  `gpu-timing-budgets.json`'s llvmpipe profile budgets `Forward` (15.3 ms, a 0.33 share) from five runs that fit
  every existing budget. `GoldenRender.GpuTimingSplitsMainIntoTheScopeThatDrew`, `GpuTimingExportUnit.*`,
  `BuildIntegrity.GpuTimingMatchesTheRustRenderersTaxonomy`.
- A failed Windows package step prints the tail of every CPack generator log (NSIS, WiX) from
  `_CPack_Packages`, through the hub's `Write-CPackGeneratorLog`; ANTfrastructure moves to `ff0235f5` for it.
- The Windows NSIS installers build again: since the glTF bridge, OxidANT's `profiling` license texts were
  staged under their whole repo path, and the NSIS source path reached 268 characters. The hub's
  `stage-cargo-licenses.py` now stages a workspace text as `workspace/<file name>`; ANTfrastructure moves to
  `d9379d1a`.
- A glTF material without `pbrMetallicRoughness`, and the fallback for a primitive without a material,
  take glTF's defaults in the cgltf `GltfLoader` (owner decision 2026-11-17): white, metallic 1, roughness 1,
  instead of the engine's 0.8 dielectric whose roughness came from `shininess`. The Rust loader already did; the
  two parsers now agree on every material.
- The C++ clouds march at half resolution by default (owner decision 2026-11-16; OxidANT flips
  its own default with it). The cloud goldens now grade the half path with unchanged thresholds;
  `HalfResolutionCloudsKeepOffTheSlabAndCloseToTheFullMarch` and
  `BuiltInStagesRecordInTheFrameOrder` still render the full march.
- A path-traced bounce that misses sees the sky the raster draws, as the Rust renderer's does:
  the skybox's cube map (or the navy with the skybox off) times 0.35, the Rust default ambient
  strength times environment intensity, which the C++ engine has no setting for. It was a fixed
  white-to-blue gradient at half intensity, which camera rays keep. Toggling the skybox restarts
  the running mean. `GoldenRender.PathTracedMirrorReflectsTheSkyboxItDraws` checks a mirror card
  against both skies; under the dimmer DOOM2016 sky, `AddedModelAppearsInPathTracing` and
  `PathTracedMaskCardShowsItsCutout` read past the noise in the shadow rig's slab shadow.
- `GoldenRender.GuiInputSweepNeverCrashesOrLosesTheDevice` runs in CI again, weekly: `linux-x64.yml`'s
  `gui-sweep` job (Sundays, or a dispatch with `gui-sweep`) builds the debug tree and runs only it on
  llvmpipe with sync validation, under a 90-minute ctest timeout; every push still excludes it.
- The Linux x64 lane uploads the gcc job's coverage to Codecov too, flagged `gcc` (the
  `gcovr.cfg` Cobertura report over `Src/`, from the CPU suites); clang's upload is now flagged `clang`.
- The C++ renderer records its passes through a stage registry
  (`kataglyphis.vulkan.render_stage_registry`): each pass is a `RenderStage` with an explicit
  order and record, skip, resize and shader-reload hooks, and `VulkanRenderer::addRenderStage`
  adds one without editing the renderer. Frames, pass names and GPU timing names are unchanged.
- The renderer no longer holds the GUI: `App::run` owns the settings the editor writes
  (`RenderSettings`) and the feedback it shows (`RendererFeedback`), and passes the settings to
  `VulkanRenderer` by const reference each frame. The one-shot requests and the inspector's reset
  after a load are applied by `applyRendererFeedback` after the renderer's update; frames render
  as before.
- `resolveModelPath` and the skybox lookup cache the `Resources` directories above the working
  directory, so a miss probes each of them once instead of every parent directory up to eight
  levels. Hits resolve to the same path as before; a chdir or a file created after a miss is
  still seen.
- Vulkan creation and allocation calls go through `vkCheck` (`common/Utilities.hpp`): it unwraps
  a `ResultValue` or checks a bare result and, as `ASSERT_VULKAN` did, logs critical and aborts on
  failure. All 40 call sites in 23 files moved and the macro is gone; `BuildIntegrity` rejects it.
- OxidANT moves to `7c81619`: the Rust renderer picks its adapter (discrete before integrated before
  CPU, `--adapter`/`KATAGLYPHIS_ADAPTER`, a Use button that relaunches the viewer), names it in a
  browser and hints at Windows' High performance setting on an integrated GPU, scales its internal
  resolution (Auto holds a frame-rate target) and offers Low/Medium/High/Ultra presets, Medium by
  default on a browser's integrated GPU. The web demo the docs build publishes carries all of it.
  RUSTSEC-2026-0543 (chrono unmaintained) is ignored there until a move to jiff or time.
- OxidANT moves to `fe273c9`: the Rust renderer marches clouds at half resolution by default, as
  the C++ one now does, and its debug build compiles the renderer crate at opt-level 1 (the path
  tracer's CPU BVH build drops from 16-21 s to under 2 s). No shader, crate or licence text changes.
- OxidANT moves to `ae01294`: its renderer inflates Zstandard-supercompressed UASTC KTX2 with
  `ruzstd` 0.9.1, bounded per level, instead of `basisu`'s `ruzstd` 0.7.3 (RUSTSEC-2026-0344, a
  decompression bomb). Only the wasm demo's staged crate texts move with it.
- OxidANT moves to `04f7a0e`. Its texture streaming evicts levels the camera no longer needs,
  copies resident levels on the GPU when a texture steps, and caps the CPU level chains it keeps
  (256 MiB interactive). Rust only: no shader, crate or licence text changes.
- OxidANT moves to `216b0a1`. Its Rust renderer draws every scene draw indirectly, from
  arguments a GPU draw cull writes (frustum and occlusion per draw, casters per cascade; a new
  `DrawCull` GPU timing pass, which `Compare-RendererTimings.ps1` requires of the Rust dump, as
  every raster frame with draws records it), and streams material mips by screen-space need. The
  WGSL-only `draw_cull/draw_cull.slang` joins the imported shader manifest; no crate is added, so
  the packaged and the wasm demo's licence texts are unchanged. The C++ engine renders as before.
- OxidANT moves to `026ef42`. Its Rust renderer records every frame through render graph v2
  (derived pass order, culling, pooled and aliased transient targets) and transcodes Basis
  ETC1S/UASTC KTX2 and glTF `KHR_texture_basisu` to BC7, ETC2 or ASTC; the docs site's wasm demo
  carries the two new crates' licence texts (`basisu`, Apache-2.0; `ruzstd`, MIT). The shared
  `brdf.slang` drops `geometry_smith` and `traced.slang` its dead `sky_model` import, so
  `BuildIntegrity.EveryImportedSlangModuleIsUsed` loses its exemption list and
  `tests/brdf_test.slang` calls `geometry_smith_k`. The C++ engine renders as before.
- OxidANT moves to `78303c2`. The C++ path tracer imports its shared `common/path_estimator.slang`
  (RNG, seed, Russian roulette, the bounce) instead of keeping copies, and a bounce weights by
  `brdf_sampled`, Epic's Smith remap for sampled light (`k = alpha / 2`): a white metal at
  roughness 0.3 returns 0.901 of a uniform sky at 60 degrees instead of 0.668. The furnace
  oracle follows the remap; the rig furnace runs at roughness 0.8, where the BRDF's directional
  albedo stays below 1, with bounds 0.977-0.988.
- PCF compares each tap at the receiver plane's depth beneath it (OxidANT's
  `common/shadow_pcf.slang`), so a receiver sloped against the light no longer shadows itself
  at larger radii: the shadow rig's darkened pixels at the default radius 2 drop from 21.1 % to
  7.8 % of the frame, with the shadow kept.
- The clouds take OxidANT's estimator: a sky ambient (the analytic sky for the C++ engine),
  three sun scattering octaves, exact in-scattering per step, up to four times the slider's
  steps on a long path, and a noise volume whose every channel tiles, sampled from its middle at
  the box centre. Scale alone sizes the box now; Density only thins the cloud. The default
  Scale becomes 630 x 3.15 x 630, the same box at the default Density.
- `Compare-RendererTimings.ps1` treats the Rust renderer's FXAA pass as optional.
- The C++ renderer requires Vulkan 1.3's dynamic rendering and synchronization2, and a device
  without either is skipped with the reason logged. Every pass (shadow cascades, forward,
  deferred geometry and lighting, sky, post with the editor) begins with `vkCmdBeginRendering`
  instead of a render pass and framebuffer, so a swapchain recreation rebuilds no framebuffers.
  Every barrier is a `vkCmdPipelineBarrier2` with explicit stage and access masks. The deferred
  lighting pass texel-fetches the G-buffer as sampled images instead of reading input
  attachments.
- The frame submit is `vkQueueSubmit2`, waiting on the acquired swapchain image at the stage
  the sky pass's first barrier starts from. Synchronization validation on the Linux and Windows
  GPU lanes also checks load operations after another pass's store and shader descriptor
  accesses, two hazard classes it skipped by default.
- Adding a model builds only that model's bottom-level acceleration structure and rebuilds the
  TLAS; the models already in the scene keep theirs. A reload still rebuilds, since it replaces
  the model.
- The ray-tracing descriptor sets are no longer rewritten every ray-traced frame: every change
  they depend on (the TLAS, the raster mode, the swapchain) already rewrites them.
- The device creates queues on the graphics and presentation families only; the compute family
  it also created one on was never used, since compute work runs on the graphics queue.
- The OBJ `map_d` cut-out samples through its own `alpha_uv()` accessor, which shares the
  base-colour transform, and `ObjMaterial::get_textureID()` is gone.
- OxidANT moves to its Rust renderer parity work (`eb97c364`): the Rust WebGPU renderer gets the
  C++ editor (docks, model library, inspectors, profiler), the fly camera, the Colosseum as its
  default scene, a deferred path, the C++ shadow controls and cube-map skybox, volumetric clouds,
  and compute-shader ray and path tracing. Its WebGPU demo starts on an embedded cube and fetches
  the Colosseum on request.
- The C++ clouds march through OxidANT's shared `common/volumetric_clouds.slang`, which the Rust
  renderer's clouds use too; `compute/clouds.slang` and `compute/noise_volume.slang` only bind the
  engine's resources to it. The behaviour is the C++ one, except that a ray direction with an
  exactly zero component (a sun straight overhead) no longer meets `inf - inf` in the box test.
- The shared `brdf.slang` NDF floors roughness at 0.045 and guards its denominator at 1e-20
  instead of 1e-6, which had clipped every specular peak below roughness 0.154: highlights on
  glossy materials get brighter and smaller in every C++ shading path too.
- `Resources/assets.lock` pins AssetANT's `Colosseum-gltf` and `Colosseum-web`. Neither is in
  `KATAGLYPHIS_DEFAULT_ASSETS`: `-DKATAGLYPHIS_FETCH_ALL_ASSETS=ON` fetches both, and the docs
  build fetches `Colosseum-web` for the demo, both from releases published on 2026-11-15.
- The docs build puts `Colosseum-web.glb` beside the WebGPU demo, with the scene's
  `ATTRIBUTION.txt` and `LICENSES/` in `webgpu-demo/Colosseum-web/` and the editor fonts' notice
  and texts in `webgpu-demo/fonts/`; without the archive the demo publishes without it, with a
  warning.
- `Compare-RendererTimings.ps1` treats the Rust passes a forward timing run never records
  (`GBuffer`, `DeferredLighting`, `Clouds`, `RayTrace`, `PathTrace`, `TraceResolve`) as optional,
  like `OcclusionCull`.
- The local Renovate run of 2026-11-14 moved the submodules to their default-branch tips: Dear
  ImGui `8c36ecfb` (its default arrows are now stroked chevrons, not filled triangles), stb
  `9600522d`, VMA v3.5.0, nlohmann/json `81888ff9`, google/benchmark `cf4d7fed`, spdlog
  `6d9805df`, FuzzTest `fcde2c27` (`main`; its Abseil `20260817.0` now equals `ABSL_TAG`), toml++
  `cfd71597`, OxidANT and ANTfrastructure. The docs stack takes Sphinx 9.2.0, myst-parser 5.2.0 and
  sphinx-design 0.8.0; `uv.lock` takes its lock maintenance and the docs theme's dynamic version.
- The Windows lanes run lavapipe 26.3.0 at each arch's native vector width: the hub drops the
  `LP_NATIVE_VECTOR_WIDTH=256` pin that BACKLOG suspects of the intermittent arm64 crash, since Mesa
  26.3 deleted the BVH sort that needed it.
- Search this repository and its direct submodules for a Bash or PowerShell helper before
  adding one; shared behavior belongs in its upstream owner.
- Use the shared Windows Git helper for WSL Renovate runs on Windows checkouts, so CRLF
  `.gitmodules` does not block the hub bootstrap or dependency update.
- The shared Renovate driver now checks every direct submodule against its remote default branch
  and initializes missing checkouts when applying. FUZZTEST's release branch remains for the
  separate branch-sync command; its old Renovate approval and release-line rules were removed.
  The wrapper can bootstrap an absent tooling hub for a real apply.
- Shared shader math and WebGPU Slang sources now belong to OxidANT. The Vulkan build imports
  its pinned manifest and source tree through ANTfrastructure's Slang drivers; source-integrity
  gates inspect both owners without retaining local source copies.

- **The README header shows BeschleunigerBallett's own logo, `images/logo.svg`** (2026-10-21,
  owner): a ballerina ant in a tutu on the RGB hello triangle, from the family set
  DocumANTation's `scripts/make_repo_logos.py` draws. `images/logo.png`, and `Engine_logo.png`,
  `Engine_logo.bmp` and `faviconNew.ico`, which the installers and the Linux desktop entry show,
  are rendered from it at their sizes (256, 256, 200 and 16 to 256 px).

- **The docs site shows BeschleunigerBallett's own logo** (2026-10-21, owner): `docs/source/conf.py`
  sets `html_logo` and `html_favicon` to `images/logo.svg` after `setup_theme()`, in place of the
  theme's shared wireframe.
- **Rust is always in, and the engine links only OxidANT's cxx bridge** (2026-10-21, owner
  2026-10-20: every Rust feature is mandatory). Gone: the `RUST_FEATURES` option, every
  `if(RUST_FEATURES)`, the `USE_RUST` define and `#if USE_RUST` in `Main.cpp`, the 15 presets'
  `"RUST_FEATURES": "ON"`, the OFF preset `x64-Clang-Windows-Release` and its build preset
  (`windows-clang-release-wix` packages `x64-ClangCL-Windows-Release` now, so the Pester suite allows
  no shared Windows `binaryDir`), the analyzer's `-DUSE_RUST=1`, and `run-cargo-lints.sh`'s
  `--features`, which OxidANT 3.0.0 refuses. `third_party/OxidANT` moves to 6aa85f8, whose
  `crates/cxx_bridge` (`kataglyphis_cxx_bridge`) depends on `cxx` alone; Corrosion imports it instead
  of the root `oxidant` staticlib, which links GStreamer and the ORT loader the engine never calls. So
  `setupapi` and `cfgmgr32` (58f1f76a) leave the Windows link, and the header is
  `oxidant_bridge/lib.h`. `RustBridgeUnit.CallsIntoRust` calls the bridge in every lane's commit suite.
  In `:latest`: `linux-debug-clang` passes 706 ctest entries, `linux-debug-GNU` 663, the riscv64 cross
  build 663 under QEMU; the release `GraphicsEngine` needs libvulkan, libstdc++, libgcc_s, libm and libc
  alone, and the WebGPU demo builds (9 030 191 bytes, in budget). In `:winamd64` clangcl-debug passes
  657 tests plus the compile suite, and the release `GraphicsEngine.exe` imports no SetupAPI, CfgMgr32
  or GStreamer DLL; `:winarm64` cross-builds the arm64 release.
- **Three stale lines** (2026-10-20). `Build-Windows.ps1`'s hub guard named the hub of 2026-09-25,
  but the build calls `Get-BuildConfigurationRow`, `New-PortableBundle` and `Get-PackageVersion
  -VersionFile`, which the hub has since 3d26fac7 (2026-10-19); it now names that commit and checks
  the three before building. AGENTS.md's wrapper map gives `Build-Windows-Container.ps1` the hub's
  `Invoke-RepoContainerBuild.ps1`, which it runs. `Documents/packaging/WelcomeFile.txt` is deleted:
  the hub's `CPackCommon` reads only `docs/packaging/WelcomeFile.txt`.
- **The docs site keeps riding `linux-x64.yml`** (owner, 2026-10-20). It keeps `paths-ignore` for
  docs-only commits and `cancel-in-progress` off `main`, so a docs-only commit publishes the site with
  the next code push, and a newer push to `develop` can cancel a publish in flight; AGENTS.md § The
  docs site records both as accepted. No workflow change.
- **OxidANT c4b2bad -> 20a03fb** (2026-10-19): the `oxidant` staticlib now builds OxidANT's ESP32
  bridge on desktop (`kataglyphis_esp32`, `serialport` without libudev); the renderer crate changed
  only in comments. In `:latest`, `linux-debug-clang` with the Kompute playground builds and ctest
  passes 705 of 705, `GraphicsEngine` links no new library, and clippy plus rustfmt pass.
- **`Build-Windows.ps1` takes its configuration rows, portable bundle and MSIX version from the
  hub** (2026-10-19): `Get-BuildConfigurationRow` replaces its `Get-BuildConfigurationSpec`, and
  `Build-Windows-Container.ps1`'s own table read, which now applies `BuildDirEnv`, hands a set one
  to the container and throws on an unknown configuration instead of skipping it.
  `New-PortableBundle` does the *Portable bundle* step through the build's logged runner, and
  `Get-PackageVersion -VersionFile VERSION.txt -Required` replaces the `Test-Path` guard. In
  `:winamd64` the rows match the old function with and without the `*Env` overrides, the version
  reads 1.5.2.0 as before while a missing `VERSION.txt` throws, and on a CPack build the new step
  returns one result object and writes the same bundle and packages as the old one.
- **The pinned clang-format is the hub's to find** (2026-10-19): `run-static-analysis-format.sh`
  calls `code_quality_require_pinned_clang_format` instead of its own lookup and `PATH` prefix, and
  `Build-Windows.ps1` no longer reads `LLVM_RELEASE` out of `versions.env`: the hub's
  `Invoke-ClangFormatCheck` requires `LLVM_WINDOWS_VERSION` by default (23.1.3, as `LLVM_RELEASE`).
  In `:latest` the gate takes `/usr/local/llvm-target/bin/clang-format` 23.1.3, passes the 217
  files, fails a planted deviation and refuses `LLVM_RELEASE=99.9.9`; in `:winamd64`
  `Build-Windows.ps1 -SkipBuild` passes the same 217 and `LLVM_WINDOWS_VERSION=99.9.9` refuses
  `C:\llvm-patched`'s 23.1.3.
- **`scripts/linux/lib/common.sh` loads the hub's core modules, with no fallbacks** (2026-10-19):
  `logging.sh`, `platform.sh`, `verify.sh`, `parallelism.sh`, `vulkan-env.sh`, `tool-checks.sh` and
  `load-versions-env.sh` through `antfrastructure_source`. Its own module search (`source_module`,
  `have_module`), the logging fallback, `get_build_jobs` and `antfrastructure_version` are gone:
  the bootstrap fails without the hub, so none of them could run. `cmake-configure-build.sh` and
  `run-debug.sh` read `VULKAN_VERSION` with `load_versions_env` in a subshell, so an exported
  `VULKAN_VERSION` now also picks `cmake-configure-build.sh`'s default setup script. In `:latest`
  the old and the new library define the same helpers, and the hub's `cmake_build_jobs 4000`
  (7), the default Vulkan setup script and `run-debug.sh`'s SDK version come out the same.
- **The generated-artifacts suite is the hub's** (2026-10-19): `windows-x64.yml`'s `pester-tests`
  job runs `third_party/ANTfrastructure/shared/windows/tests/Repo.GeneratedArtifacts.Tests.ps1` over
  the pathspecs in `scripts/windows/generated-artifacts.txt`, and this repo's copy of the suite is
  gone. Its `**/__pycache__/` matched no file in git; the list says `**/__pycache__/*`. Under Pester
  3.4.0 the suite passes this tree (2/2) and fails a fixture repo with a tracked `__pycache__` file.
- **The scenes come through the hub's fetcher** (2026-10-19, hub CON98): `cmake/FetchAssets.cmake`
  calls `kataglyphis_fetch_data(LOCK Resources/assets.lock DEST Resources/Models EXTRACT ONLY
  crytek-sponza Dinosaurs)`, without `ONLY` under `KATAGLYPHIS_FETCH_ALL_ASSETS`, so its own
  download, hash, cache and stamp code is gone (245 lines to 36). A configure and `cmake -P` now need
  Python 3.12+ on `PATH`: `:winamd64` and `:winarm64` have `C:\temp\cpython\PCbuild\amd64\python.exe`
  (3.15.0), `:latest` `/opt/venv/bin/python3`. In all three images the old and the new module
  extracted the same 44 files and stamps and each took the other's stamps as up to date; a real
  `cmake --preset linux-debug-clang` in `:latest` fetched the same 44.
- **The agentic-loop runners are watched copies of the hub's templates** (2026-10-19):
  `.antfrastructure-shared.manifest` declares `agentic-loop-sh` and `agentic-loop-ps1`, and
  `sync-shared-config.sh --check` compares their bodies. `Run-AgenticLoop.sh` takes the loop name
  from the checkout's directory (`LOOP_NAME_OVERRIDE` wins) and sets `-euo pipefail` after its header,
  so `--help` prints lines 2-29 (`head -29 | tail -28`), the same text as before;
  `Invoke-AgenticLoop.ps1` gains the template's comment line. The previous copies fail the check.
- **`test-check-deb-layout.sh` runs on the hub's `lib/test-harness.sh`** (2026-10-19): the same six
  cases as `t_assert_rc`, so a failing `.deb` must exit 1, not any non-zero code, and a miss prints
  the gate's output. `linux-x64.yml`'s `deb-layout` job fetches the hub submodule for it. In
  `:latest` it counts 6 assertions, as the old suite did 6 checks, and fails when the gate never
  fails, skips the stray-file check or stops requiring the icon.
- **`release.yml` calls the hub's `release-publish.yml`** (2026-10-19, hub c3fc7585): `stage: check`
  before the lanes, `stage: publish` after all five, with this repo's collector options in its
  `collect:` block. `scripts/linux/collect-release-assets.sh` and its suite are gone, and so is the
  suite's step in `linux-x64.yml`, whose job runs the `.deb` layout suite alone (`deb-layout`). Over
  uploads shaped like this repo's, in `:latest`, the hub's collector with those options gathered
  the same 15 files as the old script.
- **The docs site publishes through the hub's `build-docs.yml`** (2026-10-19). The x64 `release` job
  uploads `docs/build/html/` as `bb-docs-site` after the wasm budget, and `linux-x64.yml`'s new `docs`
  job hands it to the hub's reusable lane: the hub's `.htaccess` (HTTPS redirect, HSTS, the FTP state
  file hidden) and 404 page go in, a dead internal link or anchor fails the job, and the upload runs
  on a push to `develop` or `main` only. Before, the release job uploaded on every event but a
  dispatch, pull requests included, with `continue-on-error: true`. The `SERVER`/`USERNAME`/`PW`
  inputs left `reusable-linux.yml` and its callers (hub 89b098c9). `release.yml` downloads every
  artifact of its run, so `collect-release-assets.sh` skips both uploads of the site; its suite
  proves it. Built in `:latest` from an LF clone and staged by the hub's `docs-site.sh`: 486
  documents, 0 dead links or anchors.
- **The README is a short overview** (2026-10-19, owner: every README in the family): header,
  badges, one paragraph, six highlights, the quick start (cloned over https) and one row per guide,
  after ANTfrastructure's README rule. What left it moved into the docs: the scene licence table to
  `docs/source/getting_started.md` § Scenes, the full feature list, the repository map and the
  roadmap to `docs/source/README.md`, the literature list to the new `docs/source/literature.md`,
  and the WSL2 pointer to the troubleshooting section. Contributing, contact and licence are the
  family page's (`docs/repository-family.md` in the hub).
- **The family's ant replaces the old logos** (2026-10-17, owner: one icon in every repository):
  `images/logo.png` in the README, and `Engine_logo.png`, `Engine_logo.bmp` and `faviconNew.ico`,
  which the installers and the Linux desktop entry show. `faviconNew.ico` now holds 16 to 256 px,
  where it had 16 px only, and `Engine_logo.png` is 256 px, the size of the `hicolor/256x256`
  folder it is installed into (it was 200 px).
- **`docs/source/wsl2_vulkan.rst` is in English** (2026-10-19), with every command and fact kept,
  and without the chat assistant's closing offer it ended with. `getting_started.md` clones over
  https, as the family's repositories and submodules do.
- **`docs/LICENSES-README.md` is in English** (2026-10-19). Every licence, pin, version, path and
  date is unchanged; the translation changes no fact.
- **The docs link the hub instead of restating it** (2026-10-19). `AGENTS.md` keeps this repo's
  half of the CI rule, Renovate, the container transports, the sanitizer modules, the branch sync,
  the history rewrite and the riscv64 lane, and links ANTfrastructure (pinned at a447ef3c) for the
  rest; `docs/container-build-caching.md` keeps its measurements. Three stale facts went with it:
  `--apply` rewrites `requirements.txt`, actions and CMake pins too, not only gitlinks;
  microsoft/STL#6294 is closed (#6298, not yet in the image's VC Tools); the agentic loop needs
  OpenCode v2. `/plan` and `/execute` include the hub's task prompts instead of a copy, and
  `doc-dupes-hub.allow` turns the hub's `doc-dupes --against-hub` gate on.
- **The site uses the family theme's `setup_theme()`** (2026-10-19) instead of loading DocumANTation's
  frozen `conf_base.py` by path: Markdown links and GitHub heading anchors resolve on the site,
  links to unpublished repository files go to GitHub, and the logo, favicon and title are the
  family's. The `custom.css` symlink went; `beschleunigerballett.css` keeps the dark hero. The API
  tree view's 176 dead anchors (Exhale links its labels with their case kept, docutils lowercases
  the ids) now point at the ids, through the theme's own hook since DocumANTation a58ae23 (hub
  89b098c9); `conf.py`'s copy of it went.
- **The fourteen hand-written guides are on the site** (2026-10-19). `docs/*.md` (path tracing,
  clouds, the shader pipeline, GPU golden testing, …) moved into `docs/source/` and its toctree,
  where Sphinx never read them before. Every link and code pointer to them follows, the
  `BuildIntegrity` checks that read their markers included; their links into the hub go to GitHub.
- GPU tests share one guard, `Test/commit/VulkanEngine/GpuTestGuard.hpp`: with OxidANT's `KATAGLYPHIS_REQUIRE_GPU`
  set, `SKIP_WITHOUT_GPU()` and `SKIP_WITHOUT_FRAME_CAPTURE()` fail instead of skipping, and so does a golden's
  render helper through `frameCaptureAvailable` (the punctual-light and Sun goldens skipped on their own flag).
  `run-ctest.sh --virtual-display` and the riscv64 GPU shards set it, so a broken Xvfb or GLFW platform no longer
  turns the Linux GPU suites green. `BuildIntegrity.EveryGpuTestGuardsThroughTheSharedHeader` (which also refuses a
  test that asks a harness for frame capture itself), `BuildIntegrity.LinuxGpuRunsRequireTheGpuBeforeTheirVirtualDisplay`,
  `GpuTestGuardUnit.*`.
- The C++ bridge crate builds with Cargo's `--locked` (`corrosion_import_crate(... LOCKED)`).
- `--version` prints `GraphicsEngine <version> (Vulkan <API version>, OxidANT <version>)`, asking Rust, so the packages'
  `--version` smoke tests prove the bridge links and runs, and the About window gains an OxidANT row. A start no
  longer prints the bridge's 42 to stdout. `RustBridgeUnit.ReportsTheOxidantVersionItWasBuiltFrom` replaces
  `RustBridgeUnit.CallsIntoRust`. `Main.cpp` imports its modules below its includes: GCC 16 redefined the standard
  library when `<cctype>` followed the imports of `config` and `oxidant_diagnostics`, which the GNU preset's build
  stopped on; `BuildIntegrity.NoTranslationUnitIncludesAHeaderAfterAnImport` holds every .cpp to that order.
- `corrosion_add_cxxbridge` lists OxidANT's bridge files (`gltf.rs`, `diagnostics.rs`), each its own
  `oxidant_bridge/<area>.h`, included from .cpp files only. `BuildIntegrity.CxxbridgeFilesAreExactlyOxidantsBridgeFiles`,
  `BuildIntegrity.BridgeHeadersAreIncludedFromCppFilesOnly`.
- Docs no longer contradict the code: the modules both renderers share (eight of OxidANT's ten), `path_tracing.slang`'s
  `material_fetch` import, the clouds' eight-argument march, the path tracer's punctual-light NEE, the in-memory
  GLB's `map_d` cut-out, why `histogram.wgsl` is hand-written, and the hub helper that sets the bridge's `CXXFLAGS`.

### Removed

- The cgltf glTF parser: OxidANT's Rust loader is the only one (owner decision 2026-11-18, after every lane
  passed on it as the default). `KATAGLYPHIS_GLTF_LOADER`, `GltfLoaderDiff.*`, `gltf_parsing_fuzz_test`, the
  `BM_GltfParse_*` and `BM_GltfLoaderParser_*` benchmarks and the `third_party/cgltf` submodule go with it;
  `BM_GltfLoaderParseCpu_CubeGlb` and `BM_GltfLoaderParseCpu_Colosseum` join `BM_GltfLoaderParseCpu_CubeTextured`.
  The packages no longer carry cgltf's license text.
- Dead dependencies (owner decision 2026-11-18): the vendored `third_party/KTX` tree (64.7 MB, mostly test images
  and library sources; linked as headers that no source included), the `third_party/tomlplusplus` submodule (built with modules, imported by nothing; the packages
  no longer carry its license text) and the configure-time, unpinned `cargo install cxxbridge-cmd`
  (`_myproject_find_or_install_cxxbridge`, whose result nothing read: Corrosion uses a cxxbridge at the lock's
  `cxx` version or builds exactly that one). `vertex::computeFlatNormals` and `BM_ComputeFlatNormals` with its
  baseline rows go too; nothing but the benchmark called it.

## [1.5.2] - 2026-10-17

### Added
- **Windows arm64 ships a setup `.exe` too** (2026-10-17), as x64 always did. NSIS has no arm64 stub,
  so it is the same x86 stub, which Windows on Arm runs emulated; the arm64 build used to drop it
  because the hub's arch gate refused that stub. The gate now reports an NSIS installer instead of
  failing it, and the `windows-11-arm` job installs it silently, checks that every installed binary
  is ARM64, starts `bin/GraphicsEngine.exe --version` from the install directory and uninstalls it again
  (`installed-run-command`). The hub moves to 6ea38c48. Owner rule of the same day: every release ships
  Windows arm64 installers next to the x64 ones.

### Changed

- 2026-10-17 — **The scenes are AssetANT release assets, not tracked files.** The fourteen scene
  directories under `Resources/Models` (518 of the 633 MiB HEAD tracked) left the tree for
  [AssetANT](https://github.com/Kataglyphis/AssetANT), one reproducible `<name>.tar.xz` per release.
  `Resources/assets.lock` pins each by SHA-256 and URL, and `cmake/FetchAssets.cmake` extracts
  `crytek-sponza` and `Dinosaurs` into `Resources/Models` at configure time through a per-user cache,
  so the paths the engine loads did not move. `-DKATAGLYPHIS_FETCH_ALL_ASSETS=ON` fetches all
  fourteen, and `cmake -P cmake/FetchAssets.cmake` fetches without a configure. The test fixtures
  (`GltfTest`, `ShadowTest`, `Plane`, `VikingRoom`, `plane.obj`, `suzanne.obj`) and
  `Resources/Textures` stay tracked, and the history keeps every scene: nothing was rewritten.

## [1.5.1] - 2026-10-17

### Fixed

- 2026-10-16 — **The Linux packages start outside the build image.** 1.5.0's `.deb`, tarball and
  AppImage need GCC 16.2's `libstdc++` (`GLIBCXX_3.4.36`, newer than any distro's) and carry
  none; the `.deb` claimed `libstdc++6 (>= 13.1)`. ANTfrastructure's
  `kataglyphis_install_linux_closure` now puts the compiler's runtime in `lib/graphicsengine/`
  together with the image's loader and glibc 2.43, and `bin/GraphicsEngine` is a launcher that
  starts the program through them (`LOADER`), so an older glibc (Debian 13, Ubuntu 24.04) is no
  obstacle: the arm64 `.deb`, tarball and AppImage start on a Debian 13 Raspberry Pi 5 (measured
  2026-10-17). The `.deb` takes only the Vulkan loader from the distro. GraphicsEngine finds its
  resources from the working directory, which the launcher leaves alone.
- 2026-10-16 — **A clean-host job proves it**: after each Linux lane, `ubuntu-26.04` and
  `ubuntu-26.04-arm` install the `.deb` with apt, check every installed ELF with `ldd`, and start
  `GraphicsEngine --version` from the `.deb`, the unpacked tarball and the AppImage.

## [1.5.0] - 2026-10-16

### Changed

- 2026-10-16 — **A push runs Linux x64 and the gates; Linux arm64, Linux riscv64, Windows x64 and
  Windows arm64 run on request** (`on-request.yml`, the ci token in a commit message, or each
  lane's Run workflow button), the family's rule in [ANTfrastructure's
  `branch-and-release-strategy.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/branch-and-release-strategy.md).
- 2026-10-16 — **Every push to `main` releases `v<version>`, and only when all five lanes are
  green** (`release.yml`). It carries the `.deb`, AppImage, flatpak (named per arch) and tarball of
  both Linux arches and the MSI, MSIX and zip of both Windows arches plus x64's installer, gathered
  by `scripts/linux/collect-release-assets.sh`; its suite runs with Linux x64 on every push. The
  Linux packages upload as `linux-packages-<arch>`, since one release run holds both arches.
  `gh workflow run release.yml --ref develop -f dry-run=true` runs it all on `develop` and
  publishes nothing.
