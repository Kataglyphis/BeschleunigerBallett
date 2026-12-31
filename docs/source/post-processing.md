# Post-processing

What the C++ engine does around the HDR target: the render scale it is drawn at, SSAO before the scene is lit,
then temporal anti-aliasing, exposure, auto exposure, bloom, the tonemap and the dither between the scene passes and the
swapchain, with the Rust WebGPU renderer's shaders, buffers and defaults. Everything here is **shipped** behaviour; open work lives in `BACKLOG.md`.

## Pipeline shape

SSAO records inside `main`, before the pass that lights the scene (below). Each frame records these stages after
`main` (and the clouds), in `RenderStageOrder`:

| Stage | Order | Runs | Pass |
| --- | --- | --- | --- |
| `temporal` | 375 | temporal AA on, but not path traced | one fullscreen pass: the clouds over the scene, joined with the mean of the last frames; then a copy into the picture post reads |
| `histogram` | 400 | auto exposure on | two compute dispatches: clear the bins, count the HDR target's luminance |
| `exposure_reduce` | 410 | every frame | one compute invocation: the bins, or the manual EV, into the exposure buffer |
| `bloom` | 450 | bloom strength above 0 | three half-resolution fullscreen passes: bright pass, horizontal and vertical blur |
| `post` | 500 | every frame | clouds over the HDR radiance unless the mean holds them, times `2^EV`, plus the bloom, the tonemapper, sRGB, the dither |
| `fxaa` | 520 | FXAA filters the frame | one fullscreen pass over post's picture |
| `hdr_present` | 540 | HDR output | the editor into a layer of its own, then that and the picture onto the surface |

The shaders are OxidANT's: `third_party/OxidANT/shaders/histogram/histogram.slang`'s `cs_clear_histogram`, `cs_build_histogram` and
`cs_reduce_exposure` compile to SPIR-V through its manifest rows, and the maths they share with the Rust
renderer's tonemap and bloom is `third_party/OxidANT/shaders/common/exposure.slang` ([`shader-sharing.md`](shader-sharing.md)). Bloom's three
passes are `third_party/OxidANT/shaders/bloom/bloom.slang`'s fragment entries behind `post.slang`'s `SV_VulkanVertexID` vertex, their threshold
and taps `third_party/OxidANT/shaders/common/bloom_filter.slang`; the tonemappers and the dither are `third_party/OxidANT/shaders/common/tonemappers.slang`. The three
modules' vector files, `third_party/OxidANT/shaders/tests/vectors/exposure.json`, `bloom_filter.json` and `tonemappers.json`, run on both
targets (`Integration.SharedSlangKernelsMeetTheirVectors`).

## The colour table

`KATAGLYPHIS_COLOR_LUT=<file>` grades the picture with a `.cube` file, as graders export it: a 3D table of 2 to 128
colours a side over 0 to 1, for display-encoded (sRGB) colours. POST's "Grade" sets how much of it shows. A file that
does not load leaves the picture as it is, and the log says why.

OxidANT's `kataglyphis_assets::color_lut` reads the file (`ColorTableFile.hpp`), and `VolumeTexture.ixx` uploads it as
an RGBA32F 3D image. `post.slang` calls OxidANT's `color_lut.slang` between the tonemapper and the dither, as
`tonemap.slang` does. Without a table, post binds one black texel and reads nothing.

## The scene targets

One set serves every frame in flight, as the Rust renderer's `RenderTargets` does, never one per swapchain image,
all at `VulkanRenderer::sceneExtent()`, the one scene extent: the swapchain's at the render scale (below):

| Target | Format | B/px | Exists |
| --- | --- | --- | --- |
| scene HDR (`sceneColor`) | RGBA16F | 8 | always: every mode draws into it, post, bloom and the histogram read it |
| the upscaled picture (`upscaled`) | RGBA16F, at the output's extent | 8 | under temporal AA below a render scale of 1; post, bloom and the histogram then read it instead |
| forward depth, SSAO prepass depth | D32 | 4 + 4 | while the forward path is picked; the prepass only while SSAO runs |
| G-buffer normal, albedo, material, dielectric, its depth | RGBA16F, RGBA8 sRGB, RGBA16F, RGBA8, D32 | 28 | while the deferred path is picked |
| FXAA intermediate | the swapchain's, at the output's extent | 4 | always |
| traced depth | R32F | 4 | while a traced mode draws |
| path-traced history | RGBA32F | 16 | while path tracing draws; the ray tracer's set binds the HDR target there |
| bloom's two | RGBA16F, at half the picture's extent | 4 | always |
| SSAO's two | RGBA16F, at half the extent | 4 | while SSAO or contact shadows run in a raster frame; else a white texel is bound |
| the picture behind the glass, with its levels, and the glass's depth | RGBA16F, D32 | 11 + 4 | while a raster frame shows glass that light goes through |
| clouds | RGBA16F | 8 | while the clouds draw |
| clouds' half-resolution march | RGBA16F, at half the extent | 2 | while they march at half resolution |
| [traced shadows and AO](traced-occlusion.md), in buffers | two 16-bit shares and their deviations, a normal, a depth | 56 | while a deferred frame traces either |
| temporal mean, the last and the next | RGBA16F, at the output's extent | 8 + 8 | while temporal AA runs |

- **A raster path's targets exist from its first frame until the switch away**, as Rust's transient pool drops
  what a frame's graph does not declare. `ensureRasterPathTargets` drains the GPU, frees the other path's targets,
  makes the picked path's and rebinds the G-buffer sets. It runs in
  `updateStateDueToUserInput` and again before `drawFrame` records, so no frame records against the other path's
  targets. A traced frame keeps the picked path's, but for SSAO's prepass: without a TLAS the same pick draws raster.
- **A feature's targets exist from its first frame until the switch off**, as in Rust's pool. `ensureFeatureTargets`
  runs where `ensureRasterPathTargets` does. It makes the targets the frame needs. It retires the rest through the
  `FrameRetireQueue`. No such switch drains the GPU, nor does one to a traced mode or back. Each image's sets are
  rewritten before that image records. The clouds' and SSAO's own sets are per image too. They are written as it
  records and take the depth that frame drew. With the clouds off, post and the bloom bind the HDR target instead. A
  new path-tracing history starts the mean over.
  Temporal AA's two pictures and the one [behind the glass](#glass) come and go the same way, and its set is rewritten before each image records.
- A new target's first layout or clear runs ahead of the next frame, in a submit nobody waits for
  (`recordAheadOfNextFrame`). With no frame in flight, as after a drain, it does wait. A drawn target needs none:
  its pass starts from `eUndefined`.
- **Frames overlap on the queue, so each target's first barrier in a frame waits out the stages the last frame used
  it in**: a pipeline barrier orders against everything submitted before it, where the per-image fence the targets
  relied on before only ordered against the frame that used the same swapchain image.
- **What it saves**, measured on llvmpipe (4 swapchain images) as the allocator's growth from 1200x768 to 1920x1080,
  which `sceneTargetFootprint()` matches to the byte: every extent-sized image together held 206.5 B/px in both
  modes before, 54.5 forward and 70.5 deferred after. At 1080p that is 108 MiB forward and 139 MiB deferred instead of
  408 MiB. SSAO's two held one byte a pixel each then. The raster targets and post's alone are 22 and 38 B/px: plan
  C6's 12 and 32 plus the SSAO prepass on the forward path and bloom's and SSAO's 6. With the features' targets made
  lazily, a raster frame without clouds holds 28 B/px forward and 48 deferred. That is 55 and 95 MiB at 1080p. Without
  SSAO forward holds 20 and deferred 44. The clouds add 10, ray tracing 4, path tracing 20.
- `VulkanRenderer::sceneTargetFootprint()` sums `vkGetImageMemoryRequirements` by row of this table;
  `Integration.SceneTargetsAreOneSetOfTheDrawnRasterPath` pins one HDR target and one FXAA intermediate, and the
  absent path, across switches, a swapchain recreation and the traced modes.
  `Integration.FeatureTargetsExistOnlyWhileTheirFeatureDraws` switches SSAO, the clouds, temporal AA and path tracing
  off and on. The allocator must shrink by each group's bytes.

## Glass

Raster draws a mesh with `KHR_materials_transmission` after the sky and before the BLEND meshes, in both paths with
forward's shader:

- `SceneBehindStage` first copies the picture and halves it level by level (OxidANT's `scene_behind.slang`). Its alpha
  holds the depth. A frosted pane reads a coarser level, by its roughness and by how far behind it the picture lies.
- The glass tests and writes a copy of the depth. The clouds, the temporal mean and the motion picture so keep the depth of
  what lies behind it. With MSAA the glass goes into the samples, after their depth was resolved.
- Glass hides nothing from [occlusion culling](occlusion-culling.md) and is itself drawn by the CPU's calls.
- One pane does not show another: of two behind each other raster shows the nearer. The [traced modes](path-tracing.md)
  show both.
- A debug view shows the pane itself among the opaque surfaces and needs no picture.

## The render scale

The scene renders at a share of the output, OxidANT's `RenderScale` (`kataglyphis_render_core::render_scale`), which
both renderers read through the same code: the C++ engine through the bridge's `render_scale.rs`
(`Src/GraphicsEngineVulkan/renderer/RenderScale.ixx`), so the rule, the ranges and the Auto controller exist once.

| Setting | Default | Range | What it does |
| --- | --- | --- | --- |
| Render scale (`render_scale`) | 1 | 0.25 to 1 | each side of the output times it, rounded, at least 1 texel; a NaN is 1 |
| Auto scale (`render_scale_auto`) | off | | the app's `AutoRenderScale` moves the scale toward the target |
| Target (`render_scale_target_fps`) | 60 FPS | 20 to 144 | the frame rate Auto aims at |

- **Every scene target and scene pass takes the scaled extent**: the HDR target, the raster paths', the traced ones
  (the ray-tracing and path-tracing dispatches), the clouds', and bloom's and SSAO's at half of it. Post, FXAA, the
  editor and the frame capture stay at the output's; the HDR and bloom captures read the scene's targets, at
  their sizes. F12's shot is an output of its own, 1920x1080 as Rust's viewer renders it: while it renders,
  `outputExtent()` returns its size, every stage resizes to it and the projection takes the whole 16:9 frame, without
  the scene viewport's remap; post or FXAA write the offscreen target, without the editor, and leave it in
  `eTransferSrcOptimal` (`RenderStageFrame::outputLayout`) for the copy. The path tracer's history goes aside for it, and
  a path-traced shot takes as many samples a pixel as that history holds, in at most 64 frames
  (`render_core::shot`, through `shotOf`). `updateSceneExtent()` derives the scene's extent from the swapchain's;
  `RenderStageFrame` and `RenderStageResize` carry both extents.
- **Post filters the scene up**: at full scale it fetches texels 1:1, as before; below it the HDR target and the
  clouds are sampled bilinearly through post's clamped sampler, as Rust's `tonemap.slang` upsamples. The projection
  takes the output's aspect, so a rounded side never stretches the picture, and SSAO's texel lookup the scene's.
- **Under temporal AA the mean has the output's size** (`pictureExtent()`), and the frames fill it up from the small
  scene: [temporal upscaling](#temporal-upscaling). Post then fetches its texels 1:1 again.
- **A new scale resizes the scene stages**, as a swapchain recreation does, but waits for nothing. `applyRenderScale`
  runs where the raster-path switch does, in `updateStateDueToUserInput` and before `drawFrame` records. A stage hands
  what it replaces to `RenderStageResize::retire`. So for the frames in flight both sizes hold memory. The path
  tracer's history is extent-sized, so its mean starts over.
  `Integration.TracedSwitchesAndRenderScaleStepsNeverWaitForTheGpu` counts the waits.
- **Auto is the app's**, as in Rust: `App::run` hands `AutoRenderScale` each frame's clock and writes the scale it
  returns. It steers raster frames only and none while a model loads, measuring the GPU's top-level passes where
  timestamps exist, else the median of the last 15 frame times, raw as Rust's `FrameHistory` records them (the
  camera's step caps at 100 ms); OxidANT's `AutoScaler` decides (steps of 0.05, at most
  one change a second and 40 frames, down by the root of the over-run, up after 2 s of headroom).
- The Renderer tab holds Rust's three rows and its `Renders W × H of W × H.` line; the viewport chip shows the
  scene's own size and percentage below full scale (`renderScaleSummary`, `renderScaleChipText`).
  `BuildIntegrity.TheRenderScaleRowsAndTextsAreTheRustEditors` holds the rows, hover texts, bindings and both texts
  to OxidANT's editor.
- `Integration.SceneTargetsFollowTheRenderScale` holds every target group's bytes at 0.5 and 0.75 to the scene's
  share of its full-scale footprint, the FXAA intermediate's to the output's, across both raster paths, the clouds, a
  swapchain recreation and the traced modes, and the path tracer's restart;
  `GoldenRender.HalfRenderScaleDrawsTheFullScalePictureInEveryMode` grades a half-scale frame of the output's size
  against the full-scale one in 24-pixel squares, forward, deferred and ray traced, and the clouds' change to it.

## The quality presets

The Renderer tab's QUALITY row is Rust's: OxidANT's `QualityPreset` table (`kataglyphis_render_core::quality`),
which the C++ editor reads through the bridge's `quality.rs` (`Src/GraphicsEngineVulkan/gui/QualityPreset.ixx`), so both editors set the
same knobs. A preset sets only these; every other setting, Auto's target included, keeps its value.

| Preset | Raster path | Temporal AA | FXAA | SSAO | Bloom | Shadow map | Cascades | PCF radius | Soft edges | Render scale |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Low | Deferred | off | Always | 0 | 0 | 1024 | 1 | 1 | off | Auto from 0.75 |
| Medium | Deferred | off | Always | 0.7 | 0.6 | 1024 | 2 | 1 | off | Auto from 1 |
| High (the defaults) | Forward | off | Always | 0.7 | 0.6 | 2048 | 3 | 2 | on | 1 |
| Ultra | Forward | on | Always, idle | 0.7 | 0.6 | 4096 | 3 | 3 | on | 1 |

- **Custom** is shown once a covered knob differs from every preset and cannot be picked; under Auto the moving scale
  is not compared, a fixed one is.
- C++'s FXAA Raster maps to Rust's Deferred only, which both read as "the raster frames without other
  anti-aliasing". No preset sets the C++ MSAA row, and High leaves it off, so the Preset row's hover text leaves out
  Rust's "instead of 4x MSAA" (`BuildIntegrity.TheQualityRowIsTheRustEditors`).
- A preset that changes the shadow map or the cascade count raises `shadow_resolution_changed`, so the renderer
  rebuilds the cascades as after the Sun tab's controls.
- Soft edges read the shadow maps 24 to 56 times a pixel, the square filter of radius 1 nine times.
- **The startup preset** is Rust's: `App::run` applies the bridge's `native_startup_preset` for the adapter in use,
  `quality::for_adapter` outside a browser, which is High on every class (llvmpipe included). Only the browser demo
  starts lower, Medium on an integrated, virtual or unknown GPU and Low on a CPU. The golden harness pins its own settings.

## MSAA on the forward path

`msaaMode` (the ANTI-ALIASING section's MSAA row) gives the forward pass four samples a pixel. It is off by default. The
Rust renderer has no such row: its forward pass always takes four. Deferred and traced frames take one sample, and the
row is greyed there.

- The targets: `Rasterizer::createFrameTargets` adds the samples' colour and depth and the depth's spread. They exist only
  while forward draws with MSAA. A switch goes through `ensureRasterPathTargets`, which waits for the device, as a
  switch of the raster path does.
- The colour: The pass resolves into the one HDR target at its end. That is the plain mean of the samples' linear light,
  as in Rust. A very bright sample can therefore outweigh its pixel. The sky and the BLEND meshes draw into the same
  samples. MASK materials discard as at one sample, without alpha to coverage, as in Rust.
- The samples: Only temporal AA below a render scale of 1 reads them, each at its own place (`temporalReadsSamples`).
  Only then are they stored. Without temporal AA their image is transient: a tile-based GPU need not back it with
  memory.
- The depth: `Src/GraphicsEngineVulkan/renderer/DepthResolvePass.cpp` draws OxidANT's
  `third_party/OxidANT/shaders/depth_resolve/depth_resolve.slang` after the pass. It writes each pixel's nearest sample
  into the depth that the clouds and temporal AA read, and the spread for [the clouds](clouds.md): the farthest sample
  and the share of samples behind the surface. Only the clouds and temporal AA read them. A frame without both draws no
  resolve.
- SSAO keeps its prepass of one sample a pixel. At one sample the forward pass tests against that depth
  (`forwardDepthIsPrepass`); at four it draws a depth of its own, as in Rust.
- The limits: `forwardSampleCount` (`Src/GraphicsEngineVulkan/vulkan_base/PhysicalDeviceChoices.hpp`) asks the device for four samples in colour, in
  depth and in a sampled depth. Without them the pass stays at one and the log says so once.
- The tests: `GoldenRender.MsaaSoftensTheForwardStaircaseInQuarterStepsAndLeavesFlatRegionsAlone` finds only quarters of
  a card's light at its edges. `GoldenRender.MsaaKeepsTheOcclusionAndTheShadingInsideASurface` compares four samples
  with one away from edges, with SSAO. `GoldenRender.MsaaSilhouettesInFrontOfACloudAreClouded` checks the spread, and
  `GoldenRender.MsaaSwitchesAtRunTimeWithoutAnError` every switch under synchronization validation. It also checks that
  only a reader brings the resolve.

## Temporal anti-aliasing

`Src/GraphicsEngineVulkan/renderer/TemporalStage.cpp` averages the last frames, each sampled at another place in its
pixels, so an edge shows each side's share of a pixel. Both renderers resolve with
`third_party/OxidANT/shaders/taa/taa.slang` over `third_party/OxidANT/shaders/common/temporal.slang`. Rust decides each
frame's sample, where the last frame saw a pixel and how many frames count (`kataglyphis_render_core::temporal`); this
engine asks it through the bridge (`Src/GraphicsEngineVulkan/renderer/TemporalView.hpp`). `temporal_aa` turns it on for
forward, deferred and ray-traced frames. The path tracer keeps a mean of its own and takes no jitter.

- The sample: `updateUniforms` moves the projection by the frame's place in a Halton sequence. Rasteriser, rays,
  SSAO and clouds all go by that projection, so they sample the same place.
- A still picture takes the last mean texel by texel and spans 64 frames. `TemporalScene` holds what must stay the
  same for that: the scene's uniforms, the settings no uniform carries, and a counter that every pose, move and upload
  raises.
- A moving one finds each pixel in the last frame by its depth, reads the mean there with a sharp cubic over twelve
  texels, each tone-mapped first, so no bright side grows over a dark one, and clips it to what this frame shows around
  the pixel: 1.25 standard deviations of the 3x3 neighbours, in YCoCg. The mean spans 10 frames while the camera moves
  and 16 while only something in the picture does. After the last change it goes on clipping for 16 frames, since beside
  an edge that has just come to lie there one frame alone lets most of a wrong history through.
- What moves by itself has a *motion picture*. `Src/GraphicsEngineVulkan/renderer/MotionPass.cpp` draws every opaque mesh whose model
  matrix changed or which a clip posed since the last resolved frame, and writes how far it went over the picture. A
  mesh with [several places](model-loading.md#a-mesh-with-several-places) is drawn at each. The
  resolve takes such a pixel's history from there. The two targets come with the first frame that needs them, 8 bytes a
  pixel in all, and go with the mean. A scene that stands still draws nothing here.
- No trail: a pixel whose history the clip moves by over a tenth of the display's range starts its count anew. The
  count is the picture's alpha.
- Averaged as the display shows it, `c / (1 + luma(c))` at the last exposure, so a bright sample does not outweigh the
  rest of its pixel.
- It takes the clouds in. Bloom and post leave them alone on such a frame, and auto exposure then meters them too.
  FXAA stands down: it would only blur the mean.
- It starts over after another scene, another output size, a shader reload and a path-traced frame.
- F12's shot averages 16 frames of its own. The screen's mean goes on after it.

Two limits: a moving shadow relies on the clip alone, and glass moves with the surface behind it.

### Temporal upscaling

Below a render scale of 1 the scene stays small and the mean has the output's size. The jitter lays the scene's samples
on every output pixel in turn. `temporal_reading` weighs the nine around a pixel by their distance, and the pixel's
count grows by that weight. The materials are sampled a level finer for half the scale (`SceneUBO::screenOcclusion.w`,
OxidANT's `mip_bias`), or the mean would hold a smaller picture's texture levels. The resolved picture goes into
`upscaled`, so exposure, bloom, the tonemap and the HDR capture work on the output's pixels. Another render scale keeps
the mean. Turning temporal AA on or off below full scale waits for the GPU once, since bloom's targets change size.

## The exposure buffer

One device-local storage buffer of two floats, `[adapted EV, target EV]`, as the Rust renderer's
`HistogramPass` keeps it (`Src/GraphicsEngineVulkan/renderer/ExposureStage.cpp`). `post.slang` reads `exposureState[0]` and scales the
composited radiance by `exposure_scale`, `exp2`, before the tonemap, whichever is picked.

- The editor's Adapted row shows the adapted EV with auto exposure on. Each reduce copies the buffer into its
  swapchain image's own host-visible readback, and the renderer reads that copy once the image's fence was waited,
  so the readback never stalls. It reaches the editor as `RendererFeedback::exposureEv`, as many frames late as
  the swapchain has images, since the copy is the one this image's previous frame wrote
  (`GoldenRender.EditorShowsTheAdaptedExposure`).

- **Manual exposure** (the default): the reduce writes `[EV, EV]` every frame, so switching modes leaves no stale
  value and post always reads one source.
- **Auto exposure**: the histogram counts each HDR pixel's Rec. 709 luminance into 64 bins over log2 -10 to 4
  (bin 0 is black and never counts), and the reduce takes the bins' geometric mean to the EV that puts it on
  middle grey 0.18, then moves the adapted EV towards it by `1 - e^(-dt speed)`, the same time at any frame rate.
  An all-black frame holds; a frame of no time holds; a NaN or infinite state takes the target.
- `dt` is the difference of `RenderSettings::time_seconds` between two reduces (the app's GLFW clock); the tests
  advance it by hand, and a clock that stands still holds the exposure.
- A new scene (`refreshAfterSceneChange` with new geometry) restarts the adaptation from the manual EV, as
  OxidANT's `upload_scene` does. The first frame writes the starting value, since a new buffer holds garbage.
- One buffer serves every frame in flight, so each reduce waits for the previous frames' reads in post and their
  writes (`buildBufferMemoryBarrier`, `Src/GraphicsEngineVulkan/common/ImageBarrierHelper.hpp`); the HDR target's barriers name the
  histogram's compute stage beside post's fragment stage in every mode.

## Bloom

`Src/GraphicsEngineVulkan/renderer/BloomStage.cpp`, at half the scene extent rounded down (`postHalfExtent`, OxidANT's `post_half`), into
two RGBA16F targets with one linear clamp-to-edge sampler:

- **Bright pass**: the HDR target sampled at the half-resolution texel's centre, the 2x2 average, with the clouds
  composited first when they draw (a sun they hide must not glow), times the exposure buffer's `2^EV`, less 1 per
  channel (`bloom_bright`): only what the tonemap would show past white glows. One set per swapchain image, for its
  uniform buffer; every set binds the one HDR target.
- **Blur**: the separable 9-tap Gaussian (`bloom_tap_weight`, weights 0.227 to 0.016, summing to one within 6e-7),
  horizontal into the scratch target, vertical back into the output. It moves energy four half-resolution texels
  and no further, and keeps it.
- **Composite**: post samples the output bilinearly at the pixel's uv and adds it times the strength to the exposed
  radiance before the tonemap, as `tonemap.slang` does; at strength 0 the stage does not record and post skips the read.
- Both targets start black and sampleable, cleared once at creation and on every resize (a swapchain recreation or
  a new render scale), since post binds the output on every frame. Each pass's barriers discard the target it
  overwrites after the previous frame's reads.

## The tonemap and the dither

`post.slang` maps the exposed radiance through `apply_tonemapper` (`PushConstantPost::tonemapper`), encodes sRGB and
dithers (`encode_display`, `PushConstantPost::dither`), as `tonemap.slang` does with `TonemapUniforms.display`:

| Tonemapper | What it does |
| --- | --- |
| ACES (default) | Narkowicz's fit per channel; white from radiance 7.24 |
| PBR Neutral | Khronos PBR Neutral: below 0.76 a colour shows as it is, less a 0.04 toe offset; above it the peak compresses towards 1 and desaturates |
| AgX | Sobotka's AgX, default look: an inset matrix, a log2 window of -12.47 to +4.03 stops around grey, Wrensch's sixth-order sigmoid fit, the outset and a 2.2 decode; a highlight pales towards white |

- **The photo skybox stays ACES's inverse under every pick** (`drawn_sky.slang`, `ibl.slang`): the sky's radiance,
  its IBL bake and the path tracer's misses are scene data, so a switch re-bakes nothing and changes no HDR texel.
  ACES shows the photo as shot; PBR Neutral and AgX show that radiance through their own curve (a clear blue sky
  pales). AgX has no closed-form inverse; PBR Neutral's would hold only below its compression.
  `apply_tonemapper.photo_sky` in the vector file pins what each shows.
- **The dither** adds an 8x8 Bayer threshold, centred, to the encoded value before the 8-bit target rounds it
  (`dither_offset`): under half a code, so an exact code stays exact, every aligned tile sums to zero, and the pattern
  is the output pixel's, the same in both renderers and every frame. On by default; the Rust renderer's sRGB targets
  get the dithered code decoded back to linear (`srgb_to_linear`), the web's non-sRGB canvas the code itself.

## HDR output

POST's HDR switch asks for a linear scRGB swapchain (`hdrSurfaceFormat`), whose 1 is 80 nits. Post and FXAA then draw into
a sixteen-bit picture, and the editor into a layer of its own in the SDR format its pipeline was built for.
`HdrPresentStage` puts both on the surface.

- `hdr_highlights` keeps every colour up to half of white. Above that it runs the brightest channel up to the peak, in
  paper whites, and keeps the hue. A peak of 1 is SDR.
- `hdrShown` turns the two nits settings into the shader's numbers (`render_core::hdr_display`).
- F12 draws SDR on an HDR surface too, so its PNG is the picture that every display shows.
- A surface with HDR10 alone counts as SDR. So does Windows with its HDR mode off: `DisplayHdr` asks DXGI, because
  drivers list the format there too and the desktop would clip the picture. It asks again on another
  display, on focus, and when DXGI says that the displays changed, as they do with the HDR mode.

## SSAO

`Src/GraphicsEngineVulkan/renderer/SsaoStage.cpp` runs OxidANT's `third_party/OxidANT/shaders/ssao/ssao.slang` at half
the extent. It is ground-truth ambient occlusion (GTAO), the light a point still sees under a uniform sky, from the depth
alone. The maths both renderers share is `third_party/OxidANT/shaders/common/gtao.slang`:

- Occlusion: one slice through the view vector, turned pixel by pixel over a 4x4 tile, eight depths on either side.
  A sample's height over the surface sets the horizon, so a flat surface never darkens itself and needs no bias. Each
  raised horizon hides light by its occluder's distance: less from 38.5 % of the radius on and none beyond it, as a ray
  that meets it would. Where a depth leaps over what hides the light, as over a floor seen from walking height, the next
  ones search the gap. Three depths in a row between a point and the eye are a body that goes on behind its front, such as
  a car over its floor. It hides light by how low it hangs, so the floor stays dark deep under it. It is taken to reach
  three radii back, which casts a faint halo on open floor close behind it. One or two depths may be a wire and hide no
  more than the image shows.
- Blur: 5x5 texels, each weighted by how near it lies to the plane of the texel's own surface.
- Upsampling: a lit pixel takes its four half-size neighbours by the same measure, so neither the blur nor the
  half size carries a corner's darkness over the silhouette in front of it. A wire that passes between the half-size
  texels lies on none of their surfaces and keeps its light.

Both targets hold the occlusion and the surface's nearness, 1 / distance to a factor, which tells surfaces apart. SSAO
darkens the **ambient and IBL light only**, never the direct light, in both renderers, so it must read a depth before
the scene is lit:

- **Deferred**: the G-buffer's depth, in `DeferredRasterizer`'s `beforeLighting` hook, after the G-buffer turned
  sampleable.
- **Forward**: a single-sample depth prepass of the opaque and MASK meshes (`Rasterizer::recordDepthPrepass`,
  `rasterizer.slang`'s `fs_depth_prepass`, the forward pass's culling and draw walk) into its own depth image. The
  forward pass draws over that depth (`graphics_pipeline_prepass_depth`: a tie passes, no depth write) and writes no
  depth of its own, though its depth image stays allocated while SSAO runs. The clouds read the prepass depth then.
  It exists only while SSAO runs.
- The same pick with SSAO on and off: the two pipelines must agree on every depth bit and on who wins a tie.
  The vertex outputs carry `[vk::invariant]`, which slangc 2026.24.2 turns into `Invariant` and 2026.23.1 ignores with
  a warning. With the older one the compile step sets it for every vertex shader, as `shader-manifest.json` asks with
  `spirvInvariantPosition`. `BuildIntegrity.EveryVertexShaderPositionIsInvariant` checks
  the binaries. Without SSAO a tie passes in the forward pass too. It then goes to the last draw on both paths.
- A tie passes in the deferred G-buffer pass as well. Forward and deferred then cover a tie with the same surface.
- The forward and deferred lighting read the blurred occlusion at their pixel and depth through `SSAO_BINDING` and
  `SceneUBO::screenOcclusion` (strength, the depth at infinity, contact shadows' length; w is the materials' level bias) and multiply OxidANT's `screen_space_occlusion` into the
  ambient term (`Resources/ShadersSlang/common/screen_occlusion.slang`); a BLEND surface takes none, as its texel belongs
  to the surface behind it.
  The traced modes run no SSAO, and the deferred path none while it [traces its AO](traced-occlusion.md).
- Contact shadows (SHADOWS, "Contact") are the same pass's third channel. Each surface walks that far towards the sun over
  the depth, and the lit passes take the darker of the maps' shadow and this one. They too need the prepass on the
  forward path.
- The occlusion starts white and sampleable; with strength and contact both 0 neither the prepass nor SSAO records and the
  factor is 1.
- `KATAGLYPHIS_GPU_TIMING_JSON` names the scope `Ssao`, nested in `Main` as in the Rust renderer, prepass included.

### Bent normals

"Bent normals" (off by default) lets SSAO keep the way the hidden light came from, in a second half-size target. The lit
passes turn the normal away from it, for the sky's diffuse light alone. At the foot of a wall the light then comes from
the open side. The setting works on both raster paths and does nothing while SSAO's strength is 0. [Traced
AO](traced-occlusion.md) tells how much of the sky is hidden and not where, so the editor greys the row under it. A device that binds textures per
draw, such as a Raspberry Pi 5, has no image left for the target. There the row is grey too, and the sky's light takes the
normal itself.

## Reflections

"Reflections" (off by default) lets smooth surfaces on the deferred path mirror what the picture shows. `ReflectionStage`
records after the lighting and before the sky, the BLEND surfaces and the fog:

1. Layered meshes. A clear coat, a sheen or a stretched highlight is drawn by the forward shader, later. The mirror has
   to show those meshes too, so they are drawn once more here.
2. Pyramids. `reflection_levels.slang` fills the nearest depths, halved down to one texel, and up to seven blurred
   levels of the lit picture.
3. March. `reflections_fs_main` walks each mirrored ray over the depths. Where it meets a surface the picture shows, that
   surface's light replaces the light the sky had given. The sky's part leaves by the same occlusion it was added with.

A reflection fades out towards the picture's edges and on sides seen from behind, so nothing pops. "Mirror roughness"
says up to which roughness a surface mirrors. The surfaces of step 1 show in mirrors and mirror the sky alone themselves.
A mirror shows no glass, no fog and no other mirror's reflections.

- The pyramids take about 12 bytes a pixel and exist only while the reflections draw.
- The march reads 17 textures in one stage. A Raspberry Pi 5 has 16, so the editor greys the row there and says why.
- `KATAGLYPHIS_GPU_TIMING_JSON` names the scope `Reflections`, nested in `Main`.

## Settings

The Renderer tab's POST section, with the Rust renderer's defaults and ranges (`GUIRendererSharedVars`):

| Setting | Default | Range |
| --- | --- | --- |
| `exposure_ev` | 0 EV | -4 to 4 |
| `auto_exposure` | off | |
| `auto_exposure_speed` | 3 per second | 0.1 to 10 |
| `bloom_strength` | 0.6 | 0 to 2 |
| `ssao_strength` | 0.7 | 0 to 1 |
| `ssao_radius` | 0.6 scene units | 0.1 to 5 |
| `bent_normals` | off | |
| `reflections` | off | |
| `reflection_roughness` | 0.4 | 0.05 to 1 |
| `temporal_aa` | off | |
| `tonemapper` | ACES | ACES, PBR Neutral, AgX |
| `dither` | on | |

The renderer clamps each into its range and takes the default for NaN or an infinity (`sanitizePostSetting`).

## The goldens

The harness pins manual exposure at 0 EV, bloom at 0, SSAO at 0, temporal AA and the dither off (`GoldenRenderHarness.hpp`): 0
EV multiplies by exactly 1, a strength of 0 records neither pass and the tonemapper stays ACES, so no golden that
predates the post chain changed: post's added
`min(..., 1e4)` sits above 7.24, where ACES already shows white. `goldenRenderPostSuite.cpp` grades each effect
against the frame's own HDR capture:

- `ExposureScalesTheRadianceBeforeTheTonemap`: at -1, 0 and +1 EV every sampled pixel is post's encoding of its
  HDR radiance times `2^EV` within 1.5 levels, the buffer holds `[EV, EV]`, and the radiance read back off the
  levels doubles and halves (median ratio 2 and 0.5).
- `AutoExposureConvergesOnTheFramesLogAverageAndHolds`: from a dark and a bright Sun the target lies within a
  quarter EV of the HDR capture's log-average, the first frame moves `1 - e^(-0.5)` of the way, every frame moves
  towards the target and none past it, 25 frames converge, a static scene holds, and post shows the radiance at
  the adapted EV.
- `BloomSpreadsABrightCardsEnergyAndConservesIt`: an emissive card at radiance 6 on the navy: the blurred target
  is the CPU bright pass's 9-tap Gaussian texel for texel within the half floats' rounding, holds its energy within
  2 %, spills some of it outside the card's texels and none further than four texels, every pixel is post's
  encoding of the radiance plus 0.6 times the bilinear bloom within 1.5 levels, and a pixel the bloom does not
  reach is unchanged. It then blooms with the clouds and on a path-traced
  frame, which the sync validation of the GPU run watches.
- `EveryTonemapperRampsAGreyCardFromBlackToWhite`: two unlit grey cards (1 and 0.02) through -4 to +4 EV under each
  tonemapper: every card shows one level within 1.5 of `GoldenMetrics.hpp`'s twin of its curve
  (`tonemapped_display_levels`, which `GoldenMetrics.TonemapperOracleMeetsTheSharedVectors` holds to the vector
  file), grey stays grey, the ramp never falls, starts within 3 levels of black, ends at 253 or more and climbs
  every stop through the mid-tones.
- `AColourTableGradesTheEncodedPicture`: a 9x9x9 table that bends and swaps the channels, on the golden scene. At full
  and at half strength every pixel is within 1.5 levels of the table's function of the ungraded one. No strength is the
  ungraded picture, byte for byte.
- `AnHdrSurfaceShowsTheSameFrameWithRoomAboveWhite`: the shot drawn as an HDR surface gets it equals the SDR frame below
  the knee, holds highlights above paper white and nothing past the peak, with and without FXAA.
- `DitherBreaksAGradientsBandsAndKeepsItsMean`: the golden scene's HDR target is the same under all three
  tonemappers; on the 8x8 tiles whose exact levels span under one level, the dithered tile means miss the exact
  ones by under 0.3 times plain rounding's miss, no byte moves by more than a level, and the frame's mean stays
  within 0.02 levels of the exact one away from the clamps (llvmpipe: tile miss 0.0097 against 0.18).
- `SsaoDarkensTheAmbientLightAndNeverTheDirectLight`: on both raster paths, the Sun alone renders byte-identical with
  SSAO at 0 and 1, and the sky alone darkens over 0.5 % of the frame by 3 levels or more (1.3 % on llvmpipe) and
  brightens no pixel.
- `SsaoLeavesACornerTheLightThatRaysFind`: a floor, a wall and two cards before them, white under the sky alone, so a
  pixel's radiance with SSAO over that without it is the occlusion. In the corner it stays within 0.08 (rms) and 0.03
  (mean) of what 576 rays a point find. Open ground, also behind a card, and the cards keep over 95 % of their light, to
  the cards' last pixel. Both raster paths, a radius of 0.6 and 0.3, and a centred, a docked and a grazing view.
- `SsaoKeepsTheForwardPassesPickBetweenCoplanarSurfaces`: two coplanar quads, red drawn before green, lit by the Sun
  alone. The forward path renders them byte-identical with SSAO at 0 and 1, and green covers the tie in both.
- `DeferredAndForwardPickTheSameCoplanarSurface`: the same quads on both raster paths. Green covers the tie on each.
- `TemporalAaReachesAnEdgesExactCoverageInEveryMode`: two unlit cards, so a pixel's exact radiance is each card's share
  of its square. After seventy frames the edges lie within 0.02 (rms) of it, forward, deferred and ray traced; one frame
  misses by over 0.1.
- `TemporalAaFillsAHalfScaleScenesPictureInEveryMode`: 250 frames at half scale come at least twice as close to the exact
  shares as one frame that draws every output pixel. `TemporalAaKeepsAHalfScaleScenesTextureDetail`: stripes of three
  texels on four output pixels keep over half their contrast.
- `TemporalAaKeepsAMovingCamerasEdgesSmooth`: while the camera pans by shares of a pixel a frame, the edges stray less than
  0.6 times what one frame's do, and the cards beside them keep their colour.
- `TemporalAaLeavesNoTrailBehindAMovedCard`: the card jumps aside, and the very next frame shows nothing where it was.
- `TemporalAaCompositesTheCloudsOnce`: with and without bloom the display shows the clouds as a frame without it does.
- `TheTemporalMeanStartsOverWithAnotherSceneSizeOrMode`: the frames in the mean, read off its alpha. A path-traced
  picture is the same with it on.
- `AScreenshotUnderTemporalAaIsSmoothAndKeepsTheScreensMean`: the PNG's edges against the exact shares, then the count and
  the edges of the screen's next frame.

`KATAGLYPHIS_GPU_TIMING_JSON` names the passes `Temporal`, `Histogram`, `ExposureReduce`, `Bloom` and `Ssao`, as the Rust
renderer's `TimedPass`.
