# BACKLOG

The single list of open work across the project, sized commitments and unsized ideas
together. Per-area status lives in `docs/source/` (`cpp-renderer-improvements.md`,
`shader-sharing.md`) and, for the Rust WebGPU renderer, in OxidANT's
`third_party/OxidANT/crates/webgpu_renderer/docs/webgpu-renderer-roadmap.md`; this file is
what is still to do. Finished work leaves this file; its history is in git.

Sizes: S (< half a day), M (a day-ish), L (multi-day), XL (multi-week).
Checkbox items are sized and agreed; the prose sections below the fold are unsized
candidates. A candidate graduates by acquiring a size and a decision, or gets dropped.

Priorities: **P0** broken or blocking, **P1** high value, **P2** medium, **P3** low. Sized items
sit under the heading of their priority, an area tag first (`C++`, `Rust`, `Shared`, `CI`,
`Assets`); the executor takes the first `- [ ]` in file order, so the file reads top-down by
priority. Below the fold every section is sorted the same way, each idea tagged with its level.

Checkbox states: `- [ ]` actionable (the agentic loop's executor picks these up), `- [b]`
blocked/parked (waiting on a prerequisite or an owner decision; the loop skips these and
they do not count toward its pending-task queue), `- [x]` done (pruned automatically;
history lives in git).

**GPU verification is no longer blocked on the host.** Several entries used to wait for a
console session on the RX 9070 XT. Since 2026-09-29 the Linux lane runs `GoldenRender.*` and
`Integration.*` on llvmpipe, with sync validation since 2026-10-06, and Windows x64 runs its
Release suite on lavapipe (`docs/source/gpu-golden-testing.md`). Run 37486873224 passed every test
those entries named: the path-tracing, ray-tracing and cloud goldens and
`Integration.RenderModesSelectableInGui`. Only an RX 9070 XT-specific fault still needs the
host.

## Sized

### P0: broken or blocking

No P0 item is open.

### P1: high value

- [b] `CI` **Prove the renderer on the RX 9070 XT** (S, **waits for the host**). The riscv64 GPU shards ran at
  8216e01a (run 44852183781): 15 of 16 jobs passed, and the raster shard's one failure,
  `Integration.LibraryDoubleClickLoadsTheRow`, was the editor's 2 s cap on the double-click window, gone since
  Phase 3. Both Windows lanes and both arm64 lanes run every release. Still unrun on the RX 9070 XT: the
  golden suites plus `Invoke-SyncValidation.ps1`, above all the cloud and glossy-material goldens, the
  GPU-timing goldens (`writeTimestamp2`, the nested scopes, sync-validated on llvmpipe only), the glTF and
  reload goldens over the in-place upload, the sky drawn into the HDR target in every mode, FXAA, the furnace
  and metallic goldens under multi-scatter GGX, and `Integration.SharedSlangKernelsMeetTheirVectors` (the
  vector tolerances assume correctly rounded f32 sin and cos); since Phase 4 also
  `MultiPrimitiveGltfLoadsAsMultipleMeshes`' pixel check, the shadow goldens and `Compare-RendererTimings.ps1`
  over the Rust scopes re-cut as this engine's. Since Phase 5: the app opens at the refresh rate and the
  DISPLAY toggle and Render > VSync switch present modes without a device loss
  (`VsyncTogglesBetweenFifoAndAnUncappedMode`), `GpuTimingJsonDumpIsWrittenAndSane`,
  `Integration.DebugLabelsAndNamesWorkWithoutTheValidationLayer`, a RenderDoc capture of Profile or Release
  showing the pass labels and object names, and the seven `BM_Bridge*` placeholder rows refreshed with
  `perfTestSuite`. Since Phase 6: the ray- and path-traced goldens with `TracedCameraRaysStartAtTheNearPlane`,
  the vector suite's `hdr_safe` cases (NaN and the infinities as bits) and `camera_ray` on the AMD driver, and
  by eye the traced modes with the editor docked (the lens shift through `clip_to_world`), Sponza in Release
  at its far plane of 4000 (traced coverage as raster's) and the camera close to geometry (the traced modes
  clip at the near plane as raster does). Since Phase 7: the Sky tab's Ambient slider and the Sun tab's
  direction drag (it still shows the way the light travels and must move the shadows the same way), F5 in a
  Profile or Release build, and `Test-GpuTimingBudget.ps1` over Forward, Deferred and RayTrace, which the
  analytic ambient's three `pow` per pixel reach. Since Phase 18: the traced goldens over the shared
  integrator (`PathTracedCameraMissShowsTheDrawnSky`, `PathTracedMirrorReflectsTheSkyboxItDraws`,
  `TracedHitsTakeTheirSideFromTheTriangleWinding`) and a sync-validated path-traced frame with clouds on.
  Since Phase 19: `AMirrorFacingThePhotoSunReflectsTheSkyAroundIt`, the bake's new barriers under
  `Invoke-SyncValidation.ps1`, and `TheSkyLightsShadowedGroundInEveryRasterAndRayTracedFrame` and
  `TheOcclusionMapDarkensTheSkysLightAndNotTheSuns` at their sun-less bake values.

The entries tagged *plan* come from the bridge and feature plan of 2026-11-18 (80 candidates, each
checked against the code; the ids in parentheses are the plan's). Its rules: bridge load-time and tool
work into wgpu-free Rust crates, never per-mesh or per-draw calls; share GPU work as dual-target
Slang in OxidANT, each renderer keeping its own host pass; a bridged function returns errors as values,
takes UTF-8 paths and runs inside `guarded()`.



### P2: medium

- [b] `C++` **Confirm on the RX 9070 XT that the path-tracing device loss is gone** (S, needs the
  host GPU). Cause found 2026-08-05: `path_tracing.slang`'s committed hit dropped the
  geometry index, so a hit on any mesh but a model's first read past mesh 0's index buffer.
  The kernel now adds `CommittedGeometryIndex()`, and the three tests that lost the device
  pass on llvmpipe in CI. Run
  `commitTestSuite.exe --gtest_filter='GoldenRender.PathTracing*:GoldenRender.GuiInputSweepNeverCrashesOrLosesTheDevice:Integration.RenderModesSelectableInGui'`
  on the host. Once it passes, retire the "Known issue" section of
  `docs/source/gpu-golden-testing.md`, with the `excluded=3` count and the `--gtest_filter` line
  `buildIntegrityDocsSuite.cpp` pins in it.

Loader:

- [ ] `Assets` **Texture ingest in Rust, the rest** (S each; step 3 is in since Phase 23). A stored ETC2 or ASTC KTX2
  is still refused: passing it through needs an ETC2 CPU decoder (T, H and planar modes; basisu has none) for the
  devices without ETC2, which are most desktop GPUs; ASTC could decode through basisu, and `KHR_texture_basisu`
  allows Basis payloads only anyway. Streaming chains per slot is not needed: no scene's chains reach the 1 GiB
  decode budget. Native ETC2 and ASTC upload is untested on a device that samples them (llvmpipe and lavapipe sample
  neither). The bridge sits at its budget again (62 runtime packages on all five targets since Phase 24's WebP), so
  any new runtime crate needs a reviewed raise.
- [ ] `CI` **The IBL bake's cost on emulated lanes** (S). Phase 16's bake costs 1.6 s per renderer on llvmpipe
  (irradiance 1.24 s of it: 128 x 64 taps per texel); the full x64 ctest went from 42 to 46 min. Under QEMU that
  is about 30-50 s per renderer: read the next weekly riscv64 `raster-*` shards and Windows lavapipe times. If it
  matters, either cache the bake per process (results unchanged, but test-only readback code in the engine) or
  cut the irradiance taps in the shared `ibl.slang` (changes Rust too); spherical harmonics are the third way.
- [b] `C++` **Restart on another adapter from the editor on a two-adapter host** (S; **waits for a host run**). CI
  has llvmpipe alone, so no Use button was ever pressed. On a host with an integrated and a discrete GPU, or lavapipe
  beside a GPU, the Renderer tab must list both, Use must close the window and the new process start on the other
  device (`Selected Vulkan physical device:`) with the scene argument kept, on Windows (`CreateProcessW`) and Linux
  (`posix_spawnp` of argv[0], also from the .deb's launcher); the status bar's Integrated GPU hint shows on the
  integrated one.
- [ ] `C++` **Switch the adapter in-process** (M). Use restarts the program; rebuilding the device, swapchain and
  every GPU resource on another adapter would keep the scene and the editor's state, as neither renderer does yet.
- [ ] `C++` **The library scan and the start path survive a name the code page cannot hold** (S, Windows,
  follows C9). `scanModelsUnder` (`it->path().string()`, `rel.string()`) and `resolveModelPath`'s
  `current_path().string()` abort the engine when a file under `Resources/Models`, or the working directory, has a
  name the ANSI code page cannot hold. Route them through `Shared::narrowPath` and skip with a warning, as the drop
  and the command line do since C9.
- [b] `C++` **See the device-loss breadcrumbs on a marker GPU** (S, follows C10; **waits for a host run**). No CI
  device lists `VK_AMD_buffer_marker`, `VK_NV_device_diagnostic_checkpoints` or `VK_EXT_device_fault`, so the
  marker writes, their readback, the bottom-marker analysis and the fault query never ran. On the RX 9070 XT the
  startup line must read `breadcrumbs VK_AMD_buffer_marker`,
  `Integration.SimulatedDeviceLossLogsTheBreadcrumbsOfEachImagesLastFrameOnce` must log `from VK_AMD_buffer_marker`
  with `completed` frames, and `Invoke-SyncValidation.ps1` must stay free of SYNC-HAZARD and VUID with the markers
  recorded. An env-gated endless loop in a compute pass would show a real `first unfinished` and the fault info.
- [b] `C++` **4x MSAA on the forward path** (L, plan C3 step 2; after FXAA). PipelineBuilder hard-codes one
  sample; a depth resolve for the clouds.

New in both:

- [ ] `Shared` **Path-traced reference mode, firefly clamp and .hdr export** (L, plan N7; the shared
  integrator is in since Phase 18, 66d528d9). A target sample count with a resolve-only path in C++,
  `clamp_sample` off by default, a Radiance `.hdr` encoder in a wgpu-free crate returning bytes, EXR natively.
- [ ] `Shared` **Debug views, wireframe, debug lines and a GPU memory panel** (L, plan N5; the leaf modules
  are in since Phase 6). Material and G-buffer channels from a shared `debug_view.slang`, wireframe as a line
  list over an edge index buffer, `vmaGetHeapBudgets` with `VK_EXT_memory_budget`.
- [ ] `Shared` **Cloud shadows** (M-L, plan N3; the shared shadow Slang (I10) and integrator (Phase 18) are in). Bake
  T = exp(-light_optical_depth) into a light-space map covering the cloud box's projection; raster, RT and
  both path tracers read the same map.
- [b] `Shared` **A view file shared by both renderers** (L, plan N6; after the settings schema and the
  framing). serde types bridged as `view_to_json`/`view_from_json`, `--view` in both applications and the
  golden dump; it unblocks a per-pixel renderer comparison.
- [ ] `Shared` **Better path-tracer sampling** (XL in seven parts, plan N8; the shared integrator is in since Phase 18).
  Power-weighted light picks (S), emitter NEE with MIS (L), environment importance sampling (M-L),
  Sobol or blue noise (M), ray cones (M), a thin lens (S), stochastic BLEND (S-M). One GPU-free alias-table
  builder in kataglyphis_assets that survives NaN and zero-sum weights.

### P3: low

- [b] `Rust` **WebXR** (XL) — parked.
- [ ] `Shared` **Make the forward SSAO prepass pay for itself** (M, both renderers). Since Phase 26 the forward
  path draws a single-sample depth prepass for SSAO (opaque and MASK), and SSAO defaults to 0.7 as in Rust, so it
  runs by default: on llvmpipe (Dinosaurs, 1200x768) `Ssao` takes 491 ms in forward against 4 ms deferred, as much
  as the forward draw (`Main` 1012 ms against 516 for `Forward`). Reuse the prepass as the forward pass's depth
  (LessEqual, no depth write; needs invariant positions), or measure on a GPU host first and decide the default.
- [ ] `CI` **Time the four post goldens under QEMU** (S). Phase 26's `goldenRenderPostSuite.cpp` (exposure, auto
  exposure, bloom, SSAO; 24-61 s each on llvmpipe) joined the riscv64 `raster-*` shards unmeasured.
- [ ] `C++` **A test unit that imports the renderer costs GCC 5-6 GB and 40-65 s** (M). Clang needs about 1 GB.
  Measured in Phase 22 on arm64 Debug: the import alone holds 4.9 GB under GCC, so each golden file costs
  5.7 GB however short. The thirteen such units (the eight goldens, `commitSuite`, `deviceLossSuite`,
  `editorInputSuite`, `objectNamesSuite`, `renderModesSuite`) compile one at a time under GCC (Ninja pool
  `kataglyphis_heavy_tests`), about 10 min of GCC CPU in a chain, and a local GCC build stays at -j2. A narrower
  module surface for the tests (the harness and each subject importing only what it reads) would cut both, and would make a finer golden split
  cheap. Measure as Phase 22 did: rerun one unit's compile command from `compile_commands.json` alone and read
  `wait4`'s maxrss (the CI image has no `/usr/bin/time`).
- [ ] `C++` **`CloudCompositeAndTracedSkyAreFreeOfSyncHazards` hung once on aarch64 llvmpipe** (S, needs a repro).
  A full local ctest timed out on it at 1500 s, against 20-42 s elsewhere (CI x64 20.1 s, arm64 29.6 s, two solo
  reruns 42 s). Its last line was the BLAS compaction after the model load, so it stalled in the frame loop with
  clouds and sync validation on. 15 min in, the main and frame threads slept while one thread of llvmpipe's
  7-thread compute pool spun at 100 %, with 15.5 GB available: a compute workgroup that never finished, not
  starvation. The clouds' marches are bounded (at most 128 steps; a NaN interval skips the march, an infinite one
  takes the cap), so the likelier spinner is the ray queries' `while (query.Proceed())` in
  `common/traced_hit.slang`, whose end lavapipe decides. Next: repeat the test (`--gtest_repeat`) under
  `run-ctest.sh --virtual-display` in a container with ptrace allowed until it hangs, then take the spinning
  thread's stack.
- [ ] `Shared` **One dispatch when a frame fits the segment budget** (S each, both renderers). Since C8 a
  1200x768 path-traced frame is 15 dispatches with a global barrier between each, far below 4 M segments. Against
  develop's run before it on llvmpipe, the cheap lone-card path-traced goldens took 1.15-1.33x their time (the
  raster goldens 1.09x, the heavy ones unchanged). Rust's `plan()` tiles the same way: change both or neither.
- [ ] `CI` **A parity ledger of the GPU tests** (M, plan X18). `Test/parity-ledger.json` maps each of the
  184 C++ GPU tests (129 `GoldenRender`, 55 `Integration`) to its Rust twin or a reason; BuildIntegrity fails on
  an unmapped test or a stale row.
- [ ] `Shared` **Rotate the photo sky with the sun's azimuth** (M, plan X19), on by default in both renderers
  (owner 2026-11-19). The three C++ cube lookups (with post's cloud composite) take a yaw; Rust needs only a
  flag in `sky.slang`. The IBL bake must then read the sky as drawn, turned, so `sun_mask.slang`'s search
  still finds the drawn sun; the search itself does not care which way the sky faces.
- [ ] `Assets` **Skybox faces and the cloud ambient from Rust** (M, plan B4). One
  face decode and average for both renderers; the navy gate needs a new form.
- [ ] `C++` **Fit the cascades in Rust** (M, plan B7). The first per-frame bridge call (about 1 µs, no
  allocation); brings Rust's near plane at the nearest caster to devices without depthClamp, where C++
  loses tall casters' shadows.
- [b] `C++` **Spot-light face masks** (M, plan B8; **measure the cube cost on a GPU host first**). One
  `cone_face_mask` in Rust; Rust skips faces, C++ needs per-mask pipelines or an `SV_ViewID` cull.
- [b] `Shared` **Keep punctual shadow cubes whose light and casters did not change** (L, plan X10;
  **measure first**). A fingerprint per slot; C++ tracks the layout per slot instead of discarding the
  whole cube array every frame.
- [b] `C++` **LOD chains at load time from Rust's QEM** (L, plan B11; per-level material ids first).
  Harden `qem.rs` (`remap[i]` panics on bad indices), return each level's error, pick the level by
  screen-space error at draw time; shadows and BLAS keep full detail.
- [ ] `C++` **glTF animation through one Rust animator** (XL, plan B12; the skin's rest pose is in since Phase
  5). Owner 2026-11-19: C++ animates, so FlatModel carries the animation data instead of a baked snapshot.
  Extract the animator from `ForwardRenderer` into a wgpu-free crate first; skinning in shared Slang, a
  compute pre-skin with a BLAS update for the traced modes. Since Phase 6 `load_flat` reverses a triangle
  whose joints mirror space at the rest pose; a pose that changes a joint's mirror sign needs the winding per
  frame, or both faces drawn.
- [ ] `C++` **GPU occlusion culling, then multi-draw indirect** (L + L, plan C12). A Hi-Z pyramid
  (R32Float over single-mip storage views), not occlusion queries (owner 2026-11-19; the Rust roadmap's
  queries row changes with it). GPU frustum culling alone gains nothing over the exact CPU cull.
- [b] `C++` **Tiled punctual lights from the bridged tile grid** (M, plan C13; after the shared lighting
  Slang).
- [b] `C++` **A compute-BVH fallback for the ray-traced mode** (L, plan C14 step 2; **after a device
  without ray tracing runs the raster path at all**). The RT pipeline stays as the showcase and the A/B
  against ray query (owner 2026-11-19), so step 1, the ray-query kernel, is dropped.
- [b] `C++` **Runtime-sized texture descriptor arrays** (L, plan C15; **waits for a host run**).
  `PARTIALLY_BOUND` with a capacity from the device limits; the fixed 128 slots stay as the fallback (owner
  2026-11-19). That fallback does not keep the Raspberry Pi 5 a target: v3dv offers 16 sampled images per
  stage and no `descriptorBindingPartiallyBound` (next item).
- [ ] `C++` **Material shaders the Raspberry Pi 5 can load** (L, plan C15 step 2; the owner keeps the Pi as a
  target, 2026-11-19). The uniform-index twins are not enough. `vulkaninfo` on the Pi 5 (V3D 7.1.7, Mesa 26.2.7)
  reports `shaderInt64` false, though every twin declares `Int64`; `shaderSampledImageArrayDynamicIndexing`
  false, so no variable `textures[]` index is valid and the selection logs `None`; 16 sampled images and 24
  samplers per stage against `MAX_TEXTURE_COUNT` 128; and `descriptorIndexing`, `runtimeDescriptorArray` and
  `descriptorBindingPartiallyBound` false. Three steps: material modules without `Int64` (find what emits it
  first); sampling with a constant index or one texture per draw, such as a descriptor set per draw, instead of
  a dynamic index; and at most 16 sampled images per stage on such a device. Then a run of the forward path on
  a Pi 5 under the validation layer.
- [ ] `Shared` **HDR output and a grading LUT** (L, plan N2; the tonemapper choice is in).
- [b] `Shared` **PCSS with an angular sun, cascade blending, contact shadows** (plan N3; after one shared
  cascade selection; contact shadows need a forward depth prepass).
- [b] `C++` **glTF instancing** (L, plan N4). A BLAS per instanced range, TLAS instances, instanced draws.
- [b] `Shared` **Preferences, camera bookmarks and flythroughs** (M + L, plan N6; after the view file).
- [ ] `Shared` **Temporal anti-aliasing, upscaling, specular anti-aliasing** (XL, plan N9; FXAA and the render
  scale are in).
- [b] `Shared` **KHR_materials extensions** (XL, plan N10; after the shared material Slang, N1 and the
  texture ingest). ior and specular first.
- [b] `Shared` **Editor scene tools: outline, GPU picking, light and material inspectors, gizmo, undo**
  (XL, plan N11; after the settings schema and the framing).
- [ ] `Shared` **Hillaire atmosphere with aerial perspective and height fog** (L, plan N12). A third sky
  mode beside the photo sky and the gradient; the photo sky stays the default (owner 2026-11-19).
- [b] `Shared` **A shared SVGF denoiser** (L, plan N13; after the shared integrator and the reference mode).
- [b] `Shared` **Ray-traced shadows and AO in the deferred raster path** (L, plan N14; after the TLAS
  update and SVGF).
- [b] `Shared` **GTAO with bent normals; SSR with Hi-Z pyramids** (L + L, plan N15; after the C++ ambient
  and IBL; the pyramid is C12's Hi-Z).
- [b] `Shared` **GPU particles** (XL, plan N16; parked behind the P2 work). The Rust half first, as the
  roadmap's compute-playground row.
- [ ] `Shared` **Reversed-Z for the camera in both renderers** (L, plan N17). Owner 2026-11-19: reversed-Z
  yes, photometric light units no. Moves depth-reading goldens and passes on each side.
- [b] `Shared` **Coverage-preserving MASK mips** (M, plan X11; after the texture ingest).
- [b] `Assets` **The full Rust settings schema as cxx shared structs** (L, plan B10; when the view file
  needs it).
- [b] `C++` **`GltfLoader`'s index views back to `std::span` members** (S; **waits for ANTfrastructure
  CON281**). GCC 16.2 crashed on two `std::span<const unsigned int>` data members (f7e9c7fc keeps a pointer
  and a count). Restore the span members once the image's GCC compiles them, checked first under a 4 GB
  cgroup.
- [ ] `C++` **Object descriptions and lights without a CPU wait** (S). A scene change's
  `create_object_description_buffer` (VulkanRenderer.cpp, called from `rebuildObjectDescriptions` in
  `refreshAfterSceneChange`) still makes three fence-waited `createBufferAndUploadVectorOnDevice` submits on the
  graphics queue. So a load's landing frame still waits for the frames in flight before its acceleration structures
  are recorded. Upload them through UploadQueue or the frame's command buffer, and retire the old buffers behind the
  frames in flight; count the waits as UploadQueue and ASManager do.
- [ ] `C++` **Enhanced creation and query calls whose `.result` is checked still assert first** (S). On every
  swapchain recreation (a resize, an out-of-date acquire, and now every frame dropped for out of memory):
  `FrameSync::create`'s `createSemaphore(info)` twice and `createFence(info)`, `GpuTimingSubsystem::create`'s
  `createQueryPool`, and `VulkanDevice::getSwapchainDetails`' `getSurfaceFormatsKHR` and `getSurfacePresentModesKHR`.
  At startup or shutdown: `VulkanDevice`'s `createPipelineCache` (and its retry), `getPipelineCacheData` and the two
  `enumerateDeviceExtensionProperties`; `VulkanInstance`'s instance extension and layer enumerations; `ShaderHelper`'s
  `createShaderModule` (startup and hot reload). Take the pointer overloads (the two-call enumeration with
  `eIncomplete`), and teach the gate the `.result` reads. Decide what a failed `FrameSync::create` does: today no
  frame draws again.
- [ ] `C++` **Pinch and two-finger pan on a touch screen** (S, follows C9 part 2). Rust's OrbitController pinches and
  pans (`apply_pinch`, `apply_pan`, `PAN_RADII_PER_POINT`); GLFW has no touch events, so the C++ editor has neither.
  Only on a platform layer that reports touches; otherwise mark it won't-do.
- [ ] `C++` **A kept camera's orbit after a load** (S). When a load keeps the camera (unframed after unframed), the
  orbit is set ahead at the new scene's depth along the flown view; Rust reframes every load. Decide whether a kept
  camera keeps its old radius instead, with a test either way.
- [ ] `Shared` **The idle auto-orbit** (S). Rust spins a bounds-framed scene until the first drag (`auto_orbit`); the
  C++ editor never spins. Port it behind the framing's `auto_orbit()`, off in the golden harness.
- [ ] `CI` **`run-cargo-tests.sh` forwards its arguments** (S). It calls the hub's `cargo_test.sh` without `"$@"`, so
  `--no-fail-fast` cannot reach cargo, and one crashed binary hides every binary after it.

---

Everything below is **unsized**: ideas, owner decisions and recurring chores not yet
committed to.

## Owner decisions

- **No standing omni shadow allocation.** `pointShadowMap` went as dead allocation; the
  punctual-light cubes that replaced it (2026-11-17, `PunctualShadowMaps`) allocate only for a
  scene's shadowed point and spot lights and keep a 1x1 placeholder otherwise. Keep it that way.
- **Panics come back through the bridge in every build** (2026-11-18). OxidANT's `bridge` cargo profile
  (release with `panic = "unwind"`) serves BB's non-Debug configurations, so `guarded()` turns a panic
  into an error there too.
- **C++ adopts a glTF's first directional light as the Sun** (2026-11-18), as Rust does: direction and
  colour from the file, the intensity stays the GUI's.
- **The vendored KTX tree, toml++ and the configure-time `cargo install` of cxxbridge are gone**
  (2026-11-18), as dead dependencies.

- **The plan's cross-renderer rules** (2026-11-19), each in the entries that name it:
  - Rendering: C++ takes Rust's G-buffer packing; both bake the IBL from the drawn skybox; AO acts on
    the ambient and IBL terms only; BLEND materials cast opaque shadows; a path-traced camera miss shows
    the drawn sky; traced camera rays start at the near plane; reversed-Z yes, photometric units no.
  - Defaults: Rust's Sun (radiance 5, warm white, ambient 0.35); a cloud wind range of ±100; VSync on;
    F5 in every native build; Rust's LOD off until measured; the photo sky turns with the sun's azimuth.
  - Loaders: the OBJ reader is tolerant with one mesh per `usemtl` group; a skinned node's own transform
    is ignored; scenes are framed only with their own camera or a too large far plane.
  - Platforms and passes: the Raspberry Pi 5 stays a target (128-slot fallback, a variant without
    non-uniform indexing); the RT pipeline stays; occlusion culling uses a Hi-Z pyramid; the Hillaire
    atmosphere is a third sky mode.

  - Later rules: the shared material Slang clamps metallic and flags MASK as Rust does; the OBJ reader takes
    Rust's material rules; textures decode as PNG, JPEG, BMP, TGA, GIF, PNM and HDR; C++ gets glTF animation
    through one Rust animator; both glTF loaders confine images and buffers to the glTF file's folder.

- **The bridge foundations' review rules** (2026-11-19, after Phase 2):
  - Frustum culling follows the C++ rules in both renderers and `draw_cull.slang`: an inverted or invalid box
    is visible, planes are normalised and a box up to 1e-4 outside still counts, a zero-normal plane is
    skipped.
  - The bridged cloud `sanitize` clamps every field to its editor range, and a NaN falls back to the default,
    as the shadow settings already do.
  - The Sun (direction, colour, radiance, ambient) joins `default_scene_settings()`; the drift test names its
    fields as the expected difference until C++ takes Rust's Sun with the ambient term.
  - A zero-height frame has aspect 1 in both renderers.
  - An empty `KATAGLYPHIS_MIKKTSPACE_TANGENTS` counts as unset, in both renderers; only the Rust viewer and
    the C++ engine read it, the Rust tools and tests load with the defaults.
  - `Resources/Models/GltfTest/cube_textured.gltf` stays: two path-tracing goldens reload it through the
    editor library, and `GltfFixtureRoundTrip` keeps it byte-identical to OxidANT's copy.
- **The review's follow-up rules** (2026-11-20):
  - The renderers' cloud packing keeps only the clamps that protect the shader; only the editor and the
    bridged `sanitize` hold the editor ranges, so a test or a view file may still ask for a density above 1.
  - NaN and ±inf fall back to the field's default everywhere, the shadow strength included (0.65, not 1.0).
  - Every empty frame, zero width or zero height, has aspect 1 in both renderers.
  - The Sun's ranges, `sanitize` and direction convention come with "One set of defaults".

- **Phase 3's rules** (2026-11-21): the shared vector kernels keep tight tolerances and loosen a trig output
  to the Vulkan/WGSL bound only on evidence from a device; their f64 references come from OxidANT's Python
  model; BB runs one test over every vector file. Multi-scatter GGX keeps the 14x14 spline; BB's furnace rig
  is at roughness 0.5; the lobe choice stays F(n.v). `fxaaMode` is a renderer setting, both renderers default
  FXAA to Always (Rust's presets inherit it); the ray-traced sky fills by the target's alpha; the editor's
  double-click window has no upper cap; the metallic-factor golden's bound is 0.9; `leak:glfwInit` stays.

No decision of the 2026-11-18 plan, its Phase 2 or the review's follow-up or Phase 3 is open.

## Rust renderer ideas (OxidANT)

- **[P3] Bindless material textures** for scenes with thousands of materials. OxidANT streams,
  evicts and GPU-copies material mips since 04f7a0e; bindless is blocked on slangc's WGSL output
  (no `binding_array`, no `NonUniformResourceIndex`; OxidANT's `BACKLOG.md`, "Texture streaming
  past the mip tail").
- **[P3] Golden-image CI** with reference images per GPU vendor, to catch shader regressions the
  driver-independent structural assertions miss.
- **[P3] The Rust editor's POST panel shows no adapted EV** (S). The C++ editor's Adapted row reads
  `RendererFeedback::exposureEv` from a per-image readback; OxidANT's `HistogramPass` has `read_exposure`, for tests
  only. A per-frame non-blocking map of the exposure buffer would give the Rust editor the same row.

- **[P3] Kulla-Conty's reciprocal multi-scatter.** Owner 2026-11-21: Turquin's view-only diffuse share stays
  (the BRDF is not reciprocal); Kulla-Conty needs an average energy E_avg besides E_ss, worth it once a
  bidirectional method arrives.
- **[P3] Pick the path tracer's specular lobe by E_spec.** Phase 6 measured it against the unbiased F(n.v)
  split on lavapipe (128x128, a 1024 spp reference): the MSE ratio F/E was at most 1.064 in the furnace and
  0.997-1.006 on the shadow rig, at the same cost per sample, since the 0.1 floor clamps both at most angles
  and NEE dominates the rig. `path_estimator` keeps F(n.v) (owner 2026-11-21); revisit if the floor goes or
  the path-traced goldens are re-baked anyway.
- **[P3] The GGX energy as a bound table.** A buffer or texture is the cheapest lookup per evaluation, but
  changes `brdf_direct`/`brdf_sampled` and adds bindings to two OxidANT and five BB pipelines; Slang's
  `var<private>` table cost lavapipe 2.3-2.9x. Only if the spline shows up on a device profile.

- **[P3] The ray tracer's miss returns `sky_with_sun`**, which the sky pass draws over anyway (Phase 18's
  review): drop it, or return the drawn sky as the path tracer's camera miss does.
- **[P3] A C++ furnace golden with the Sun on.** BB's furnace goldens set the Sun's radiance to 0, so NEE coming
  back into the furnace would pass them; only OxidANT's `path_integrator.json` furnace case catches it today.
- **[P3] Count BB's GGX energy evaluations in BuildIntegrity.** OxidANT's `tests/brdf.rs` counts `ggx_energy`
  call sites in its WGSL since Phase 4; BB's `rasterizer`, `deferred`, `raytrace.rchit` and `path_tracing`
  Slang evaluate it once each, guarded only by review. On lavapipe the hoist changed no frame time (LLVM had
  already moved the fit out of the light loop), so the 1.2-1.35x cost of multi-scatter GGX is not per light; a
  device profile would say where it is.
- **[P3] The arm64 lib tests still crash at 128-bit llvmpipe** (S). `kataglyphis_webgpu_renderer --lib` died of
  SIGSEGV after its first `ADAPTER:` line (`LLVM 21.1.8, 128 bits`) with no failed test in 3 of 5 parallel runs of the
  orbit clone on 2026-12-02 (the bright, web and notice workers saw it too); `--test-threads=1` passes 482/482. Loop
  it at `--test-threads 4` under gdb and record the stack. OxidANT's `BACKLOG.md` holds the sibling, "An amd64 crash
  of the GPU tests is unreproduced".

## Testing and performance

- **[P3] The load's other stages on the C++ status bar**: C++ shows only `parsing`. Rust also shows `uploading` for
  one frame, and `downloading` or `NN %` while it fetches a scene. C++ has no fetch, and its upload runs inside one
  poll; holding the parsed scene for one frame would show the upload stage, at a frame's delay.
- **[P3] A viewport chip for the load in flight in C++**: Rust's `LoadProgress` feeds both the status bar and a
  viewport chip with a progress bar; C++ has only the status bar's line.
- **[P3] A missing model override falls back to the default scene** (S): C++ loads nothing where Rust falls back; the
  editor tests rely on the no-fallback start (`EditorSession`'s `MISSING_MODEL`), so they move to an explicit empty
  start first.
- **[P3] F12's resizes on a GPU host** (XS): on llvmpipe the 1920x1080 shot's two resizes take 13-25 ms against a
  2 s Dinosaurs shot, so the renderer keeps them; time them once on a discrete GPU before anyone adds a second set of
  scene targets.
- **[P3] Name a twin adapter by something stable** (S, both renderers): twins are `#1`/`#2` in the order the driver
  lists them, so a driver that reorders identical GPUs would restart on the other one; Vulkan's `deviceUUID` or the
  PCI bus id (wgpu's `device_pci_bus_id`) would pin it, at the cost of a less readable entry.
- **[P3] A `vulkan.hpp` assert under ctest load** (S): `Integration.SceneTargetsAreOneSetOfTheDrawnRasterPath`
  aborted once in `resultCheck` right after the BLAS compaction during a full `run-ctest.sh --virtual-display` on
  llvmpipe (wave 6's local run), and passed six repeats alone; find which call returned the unexpected result.
  Seen again on 2026-12-02, in a full Integration run and as the first run of a repeat after one, always right after
  "compacted 1 BLAS" in the first forward frames; it passed 12/12 alone. The CI image has no gdb (lldb only), and
  gtest-discovered tests ignore `CMAKE_TEST_LAUNCHER`, so a backtrace needs an lldb wrapper.
- **[P3] The mobile view on a real phone** (S): OxidANT's lane proves the compact editor, the gestures and the PWA
  under Chrome's device emulation only; check them once on Android Chrome and iOS Safari (no
  `devicePixelContentBoxSize`, so winit's size path differs), with Add to Home Screen and an offline start.
- **[P3] A maskable 512 px icon from the SVG** (XS): the manifest's 512 px PNG is upscaled from `images/logo.png`
  (256 px); render `logo.svg` at 512 with a safe-zone variant for `purpose: maskable`.
- **[P3] Pinch and pan from one two-finger event** (XS): winit reports each finger's move on its own, so a pan swings
  the spread by a fraction of a percent per move; average both fingers per frame.
- **[P3] Refresh the nine placeholder perf baseline rows** (`BM_ObjLoaderParseCpu_Suzanne`,
  `BM_GltfLoaderParseCpu_CubeTextured`, `BM_UploadCpuHalf/*`, `BM_RecordCommands*`, their `label`
  says so): they come from an aarch64 WSL host (the last four on llvmpipe under Xvfb), not the
  RX 9070 XT host the file is named for.
- **[P3] Add the RX 9070 XT to `Test/perf/baselines/gpu-timing-budgets.json`.** Its only
  profile is the aarch64 WSL llvmpipe one; record five `RendersNonBlankFrame` dumps from the
  `clangcl-profile` suite on the host and add an entry by the rule the existing one records, its `build` named.
  It needs one under both workloads: `-Workload frame` and `-Workload post-chain`.

- **[P3] A photo-sky inversion per tonemapper.** The photo cube stays ACES-inverted under every pick (owner
  2026-11-28); PBR Neutral's closed form holds below 0.76 and would re-bake the IBL on every switch, AgX has none.
- **[P3] A render-scale step without an idle wait.** `applyRenderScale` drains the GPU as a swapchain recreation
  does, and Auto changes the scale at most once a second, so each step stalls a frame. Rust reallocates its
  transient targets without one; the scene targets could retire through a frame-delayed free list instead.
- **[P3] The raster-traced switch still drains**, for the clouds' one depth descriptor (`handleCloudDepthSourceChange`).
  Per-frame cloud sets, or one set per depth source, would let it retire through `FrameRetireQueue` instead.
- **[P3] The RGBA32F history only while path tracing.** Ray tracing (mode 1) reads no history, so its 16 B/px could
  exist only in path tracing; the RT pipeline's unused binding must then stay safely unbound.
- **[P3] The clouds' half-resolution target only at half resolution** (2 B/px): every cloud set binds it now.
- **[P3] SSAO's two half-resolution targets with SSAO off**: they still exist while its prepass depth does not.
- **[P3] Per-cascade culling** would need one pass per cascade instead of multiview; every Dinosaurs mesh lies in
  every cascade, so measure it only on a scene whose meshes miss the near cascades (Sponza).
- **[P3] The whole GPU suite under GPU-AV, monthly.** The weekly `gpu-av` job (X6) runs eight goldens: 571 s of
  ctest in CI, 607 s against 319 s without GPU-AV on 6 aarch64 cores. The other GPU tests read the same buffers
  through other paths (clouds, sky, picking, hot reload); a monthly dispatch over every GPU test with
  `VK_KHRONOS_VALIDATION_GPUAV_ENABLE=1` would cost about twice clang-tests' GPU run.
- **[P3] Bound-checked material reads.** GPU-AV reports only a read outside every buffer: a planted read one past
  each mesh's last material went unreported, and only the goldens' pixels caught it. A debug-only check of the
  material index against a per-object material count in `fetch_material`, or a guard region after each materials
  buffer, would catch an off-by-one read in scenes the goldens do not cover.

- **[P3] The renderer pair on more devices.** The comparison's mean ratio band is 0.9-1.1 since both renderers draw
  the golden's view (116.88 against 117.06 on aarch64 llvmpipe). Measure x64 and Windows lavapipe and the host GPU,
  and tighten further if they hold; a shared view file would let the comparison go per pixel.
- **[P3] Name ImGui's backend objects** (font image, sampler, buffers, pipeline). `ImGui_ImplVulkan` creates them
  itself, so a capture shows them unnamed: a walk over `ImGui_ImplVulkan_Data` after init, or a hook upstream.
- **[P3] Name the instance-level objects** (instance, surface, debug messenger) once a device exists;
  `vkSetDebugUtilsObjectNameEXT` takes a device, so they stay unnamed today.
- **[P3] Mesh buffers named by their mesh** (`mesh vertices 3`): `Mesh` has no index, so every mesh shares four names.
- **[P3] Coplanar pavilion faces in Colosseum.** Faces on the pavilion steps are coplanar, so which one wins flips with
  draw order (1,486 px over 64 in Colosseum-web v2, 255 even unquantized). Fix in the export or offset in AssetANT.
- **[P3] A frame that keeps failing to reset, begin or end loops on swapchain recreation** (S). Out of memory that
  does not pass drops every frame and recreates the swapchain each time; end the run after N drops in a row.

## Recurring validation runs

- **`clangcl-profile` (RelWithDebInfo)** after any perf-relevant change and before a
  release: the only configuration where the benchmarks mean something, and it builds
  `perfTestSuite.exe`.
- **Host-GPU sync validation** with `scripts/windows/Invoke-SyncValidation.ps1`
  (`docs/source/gpu-golden-testing.md`). Linux and Windows x64 CI validate on llvmpipe/lavapipe on
  every push; the script covers the real GPU.
- **Release build**: the only configuration with logging compiled out and validation layers
  absent.
- **ETC2/ASTC Basis transcodes on real hardware**: OxidANT's
  `a_khr_texture_basisu_cube_draws_its_ramp_from_etc2_or_astc` (`tests/ktx2.rs`) skips on
  llvmpipe and lavapipe, which sample neither, so those targets are CPU-verified only. Run it
  on a device that samples ETC2 or ASTC (an Android or Apple GPU, or a desktop driver exposing
  either).

## Toolchain and CI notes

- **[P2] Windows GPU-host findings** (RX 9070 XT, 2026-12-01, all already on develop): the
  `EmissiveOnTexCoord1*` golden dies with SEH 0xc0000005, and the next test's ImGui init then fails with
  "Already initialized a platform backend"; `SceneConfig` resolves models from `cwd/../../Resources`, so a run from
  the repo root finds none; the Stevedore build does not stream `Resources/ShadersSlang/build` back; the editor,
  render-scale and library goldens fail in a small RDP window.
- **[P3] clang-tidy on the module TUs does not fit a CI runner** (measured 2026-10-06). Peak
  working set per TU reaches 10.4 GB (`VulkanRenderer.cpp`), and the 16 GB `windows-2025`
  runner died with `LLVM ERROR: out of memory` on `App.cpp` (run 37466488394), so
  `Build-Windows.ps1` keeps the hub's default skip. A host with RAM to spare can tidy them with
  `-ModuleImportPattern '(?!)'` (120 s on 32 cores, 61 GB).
- **[P3] clang-cl coverage crashes the Debug suite at exit** (2026-10-02). With ASan the profile
  runtime comes from Microsoft's ASan DLL, and `initializeValueProfRuntimeRecord`
  dereferences a bad pointer (run 36997000491). Coverage stays OFF on Windows; revisit when
  the runtime matches the compiler or value profiling can be turned off.
- **[P3] `bugprone-unchecked-optional-access` is off for `Test/`**: clang-tidy segfaults in its
  dataflow on gtest bodies. Re-tested 2026-11-16 with the pinned 23.1.5 in the arm64 image, the
  check alone over every `Test/` TU: still a SIGSEGV in `dataflow::transfer`, now on one TU
  (`buildIntegrityLightingSuite.cpp`, `ShadowLightMatricesAreProvisionedInOnePlace`'s `reinit_span->first`);
  the other 67 finish, with 100 findings, every one behind an `ASSERT`. Re-enable it, and rewrite
  those, once an LLVM release fixes the crash.
- **[P3] The GUI input sweep runs weekly, on x64 only** (`linux-x64.yml`'s `gui-sweep`, since
  2026-11-16; 862 s of a 22 min job on its first run, 43948778560, so ctest stops it at 3600 s and
  the job at 120 min). Every other suite runs on every arch lane
  and every push. By design, not gaps: TSan is Linux-only (clang-cl has
  none), coverage is measured on Linux only, the Pester suites test Windows scripts on Windows x64,
  `FileReaderUnit.ReadersRefuseCharacterDevicesInsteadOfBlocking` is POSIX-only, and riscv64 runs
  four path-traced goldens in their light variant ([`ci.md` § The riscv64 lane](docs/source/ci.md#the-riscv64-lane)). OxidANT's own
  lanes run the Rust renderer tests on Windows x64, arm64 and riscv64; this repo's on Linux.

## Build-time costs and papercuts

- **[P3] An incremental container build can ship ODR-broken binaries after a module-interface
  change** (2026-07-20: consumers of a changed `.ixx` were not recompiled, an instant ASan
  heap-buffer-overflow at construction). Treat an ASan crash at object construction after an
  `.ixx` edit as build skew and cold-build first. Touching a source did not always recompile
  it either; consistent with the tar-transport mtimes, unverified since.
- **[P3] `-FreshContainer` strands the build cache** on the wcifs fallback path: the next build
  takes 367 s instead of 44 s.
- **[P3] Host `cmake` is 3.29 and cannot read `CMakePresets.json`** (`version: 10`), and host
  `ctest` cannot read the build trees; run the gtest executables directly.
- **[P3] No host LLVM** (since 2026-09-25); `docs/source/code-quality.md`'s clang-tidy commands need one.
- **[P3] Swapchain screenshots read black while the desktop session is locked**, with no error.
  Take a control capture first. The offscreen capture path the goldens use is not affected.
- **[P3] Restoring a file with `Move-Item` keeps its old mtime**, so ninja can skip the rebuild.
  Touch the file after restoring.
- **[P3] A build container can survive a successful build** (`wcifs teardown lock`). Compare the
  newest `logs/windows/build-summary-*.json` with the container start before assuming a build
  is still running.
- **[P3] `FrameCapture::copyFinished` has no caller** (XS): remove it, or use it for a capture that must not block.

## Recorded non-tasks

So the next sweep stops here instead of re-deriving them.

- Colosseum-web v3 (gltfpack `-cz`, owner 2026-12-01): not published. Against v2 it saves 0.65 MB of GLB and
  38 KB of archive with identical frames in both renderers, not worth a release; the decoder costs the wasm 4,274
  bytes, which `KHR_meshopt_compression` in the loader pays anyway.
- A burst of develop pushes can lose the middle commit's CI verdict, since GitHub keeps one waiting run per
  concurrency group (runs 44929269007, 44930561429). Owner 2026-11-23: keep the groups as they are and push
  less often.
- `agents-drift` (2026-11-23): the hub scopes it to its AI consumers, and BB's AGENTS.md is not in the hub's
  six-section template (22 findings on a trial run). `core.hooksPath` on the Pi's clone is that host's, not
  this repo's.
- `VulkanDevice::create_logical_device` (~290 lines) keeps its feature setup inline: it is a
  `pNext` chain of stack locals, and extracting it into returning helpers dangles them.
- The AS rebuild and descriptor refresh around `rebuildObjectDescriptions()` stay inline: the
  four scene-changed paths genuinely differ.
- The per-pass barrier pairs around each `vkCmdBeginRendering` differ (which images, which
  earlier readers, which later consumers) and are not a consolidation target beyond
  `buildImageMemoryBarrier`/`recordImageBarriers`.
- `FileReader.ixx`'s `readTextFile` and `fileExists` have no production caller but stay: the
  fuzz target drives all four readers, and `fileExists`'s comment records the
  throw-on-permission-denied finding.
- `Camera::set_near_plane`/`set_far_plane` have no GUI control on purpose: their defaults
  differ between debug and release, and `far_plane` feeds the cascade fit.
- Module dependency scanning (`clang-scan-deps`) is not a configure cost (measured 2026-11-16 on
  `linux-debug-clang` in the arm64 image). It is one ninja edge per C++ source, all 187 TUs and not
  only the 57 `.ixx`, rerun only when its source changes: a reconfigure took 1.5 s (16 s the first
  time after a build) and left 0 scan edges to run. All 187 scans cost 4.97 s at `-j4`, 19.8 s of
  CPU against 1837 s for the compiles (about 1 %), and the build after them recompiled nothing.
- The `windows-clang-release-wix` package preset needs no lane of its own: `Build-Windows.ps1`'s
  `--target package` on the same `x64-ClangCL-Windows-Release` tree runs the same CPack generators
  (NSIS, ZIP and WIX, the hub's `CPackCommon` with `WIX_DEFAULT ON`), and the Windows x64 lane's
  MSI lands in `dist/windows-x64` from it.
