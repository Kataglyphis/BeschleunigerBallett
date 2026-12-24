# Volumetric Clouds

The clouds subsystem (`Src/GraphicsEngineVulkan/scene/atmospheric_effects/clouds/`)
is the only one with a compute pair, a shared host/shader constants header, a
four-`vec4` `SceneUBO` block and its own GUI section. Everything here is
**shipped** behaviour; open work lives in `BACKLOG.md`.

## Pipeline shape

Three compute kernels, all Slang-authored and SPIR-V-only
(`Resources/ShadersSlang/compute/noise_volume.slang`, and `Resources/ShadersSlang/compute/clouds.slang` with two entries). Both only bind
the engine's resources: the noise texel, the box, the density and the march are OxidANT's
shared `third_party/OxidANT/shaders/common/volumetric_clouds.slang`, which the Rust WebGPU
renderer's clouds (`third_party/OxidANT/shaders/clouds/cloud_noise.slang`, `third_party/OxidANT/shaders/clouds/cloud_march.slang`) import too, so the two
renderers' clouds cannot drift apart ([`shader-sharing.md`](shader-sharing.md)). The noise
reaches the shared code through its `ICloudNoise` interface; `clouds.slang`'s `CombinedNoise`
samples the combined `Sampler3D` with an explicit LOD. A local copy of the math fails
`BuildIntegrity.CppCloudsMarchThroughTheSharedModule`:

- **`noise_main`** runs exactly **once**, from `Clouds::init` via
  `dispatchNoiseGeneration`, filling a `kNoiseVolumeExtent`^3 3D storage
  texture (`RWTexture3D<float4>`) with the shared `noise_volume_texel`, which
  covers world-space `[0, 1)` once per axis. All four channels are written from independent Worley/value-noise
  terms: `clouds_main`'s `sample_density` weights every one of `.rgba` into
  either `baseDensity` or the cirrus band, so a constant channel silently
  flattens part of the cloud shape.
  `BuildIntegrity.CloudNoiseVolumeCoversItsFullDomainAndWritesEveryChannelTheMarchReads`
  pins both the extent and the no-bare-literal-channel contract.
- **`clouds_main`** runs **once per frame**, only while clouds are on (the
  inspector's CLOUDS switch or the outliner's eye; the
  `guiSceneSharedVars.clouds_enabled` gate in `VulkanRenderer::record_commands`),
  ray-marching the noise volume into a screen-sized 2D storage texture. It runs
  **after the main pass**, because the march stops at the depth that pass wrote
  (see The estimator, below).
- **`cloud_upsample_main`** runs after it only while the inspector's Half resolution
  is on: `clouds_main` then marches a half-size target, and the upsample fills the
  screen-sized one from it by depth (see Half resolution, below).

`Clouds::init` runs `createTextures` -> `createDescriptorSets` ->
`createComputePipelines` -> `dispatchNoiseGeneration`, so the noise dispatch
comes last, after both descriptor sets point at the final image views. The
noise volume is written, transitioned and sampled entirely on the
**graphics** queue family (see Queue ownership below), so when
`VulkanDevice::graphicsFamilySupportsCompute()` is false,
`dispatchNoiseGeneration` warns and returns early instead of asserting; the
noise texture stays zero-initialized haze.

`clouds_main` binds two descriptor sets: its own (set 0: binding 0 the
`RWTexture2D` output, binding 1 a combined-image-sampler over the noise
volume, binding 2 the scene depth as a sampled image, binding 3 the half-size
march as a sampled image, which only the upsample reads, binding 4 the depth's
spread as a sampled image) and the engine's shared
render descriptor set (set 1: `GlobalUBO` at binding 0, `SceneUBO` at
binding 1), the one every other shading stage binds. That is how
`clouds_main` reads `globalUBO.inv_projection`/`inv_view` and
`scene.cam_pos`/`dirLight`/the four cloud `vec4`s without a bespoke uniform
buffer of its own.

Binding 2 holds the NDC depth of whatever the frame's main pass drew: the
forward or the deferred raster path's depth buffer (both stored and left in
`eShaderReadOnlyOptimal` by their passes' closing barriers), or, when ray or path tracing
owns the frame, `tracedDepth`, an `r32f` image both tracers write at
`TRACED_DEPTH_IMAGE_BINDING` (the primary hit through the pixel centre, `FAR_DEPTH` on
a miss, like a cleared depth buffer). The path tracer traces that extra ray only
on a frame with clouds on (`trace_cloud_depth`), as the first sample's first loop
pass (`path_integrator.slang`'s `PathDepth`), so its traversal is the path's own. The RT closest-hit shader records the
hit distance before its `KHR_materials_unlit` early return: after it, an unlit
hit kept distance 0, which projected the eye itself, so the march stopped at
once and a cloud in front of an unlit surface vanished in RT alone. The
three stages of that layout (`kCloudFullMarchSet`, `kCloudHalfMarchSet`, `kCloudUpsampleSet` in
`CloudDispatch.hpp`: the two marches differ only in binding 0's image) each have one set per depth variant
(`Clouds::DepthVariant`): the drawn path's depth, or SSAO's prepass depth, which the forward pass draws over.
Those sets are single, not per swapchain image, so a set is written only while no frame in flight may bind it.
`VulkanRenderer::handleCloudDepthSourceChange` rewrites the drawn-path variant, after a `waitIdle`, only on the
frame the drawn path's source changes: a render-mode switch, or the TLAS arriving with RT or PT selected. A
raster-path switch rewrites it in `ensureRasterPathTargets`, after the drain that frees the other path's depth.
The prepass variant is written when SSAO's prepass depth is made, after the frames that last ran SSAO, so an SSAO
switch never drains the device. Resizes and `recreateSwapChain` rewrite both, each after its own drain.

Binding 4 matters while the forward path takes four samples ([MSAA](post-processing.md)). Binding 2 is then each pixel's
nearest sample, and binding 4 the farthest one with the share of samples behind the nearest surface. A pixel that a
silhouette cuts marches twice, to either depth, and mixes the two by that share, as OxidANT's `cloud_march.slang` does.
Without samples binding 4 names the scene depth again, and one march is left. The half-resolution march reads no spread,
in Rust neither. `GoldenRender.MsaaSilhouettesInFrontOfACloudAreClouded` checks it.

## The estimator

Per pixel, `clouds_main` takes the direction of OxidANT's `camera_ray`
through the texel centre, over the product of the precomputed
`inv_view`/`inv_projection` (no per-pixel `inverse()`: Slang has none for
SPIR-V); the march itself starts at the eye and intersects the cloud box with iquilezles' slab
test (`box_intersect`; a ray direction with an exactly zero component takes
1e-30 there, so a sun straight overhead never meets `inf - inf`). The box is **axis-aligned**: centred on Offset
(`cloud.offset`), with half extents `cloud.radius` = Scale x 10; Density only
scales every noise sample, so it thins the cloud without moving the box's
edges. Until the OxidANT pin of 2026-11-16 Density sized the box too
(Scale x Density x 10); the default Scale went from 1000 x 5 x 1000 to
630 x 3.15 x 630, the same box at the default Density 0.63. No matrix is
involved. Until 2026-11 the shader built a box matrix with `float4x4(1.0)`,
which Slang fills with 1.0 in all sixteen elements rather than making an
identity, wrote the translation into the row `mul(m, v)` drops, and applied
the radius twice: the volume was a sheared slab around `x + z = -1` that Offset
could not move. `BuildIntegrity.CloudBoxIsAnAxisAlignedBoxAroundItsOffset`
rejects a matrix built from one scalar anywhere in the shader tree, and
`GoldenRender.CloudOffsetMovesTheCloudVolume` is the rendered check. The noise
is sampled box-local (`position - cloud.offset`), so moving the box carries
its clouds along.

The march runs from the box entry to the nearer of the box exit and the
**scene depth** at that pixel (`cloud_scene_distance`: the binding-2 depth back
through `inv_projection` to a distance from the eye, which is the view-space origin), so geometry in front of
the box hides it and geometry inside it cuts the march short. Its steps have
**constant length** (`marchLength / steps`), not a fraction of the distance
already travelled, which once made the quality slider a de-facto density
slider. The slider's `num_march_steps` span the box's thinnest extent; a longer
path takes proportionally more, up to four times the slider (at most 128,
`cloud_march_steps`), so a grazing view of a flat slab is not grainy.
`BuildIntegrity.CloudRayMarchesUseAConstantStepLength` guards the distinction
in both the primary and the light march. Each step:

- Samples density from the noise volume (`sample_density`: two periods of
  box-local space, 256 and 64 units, each offset by `+0.5` so the box centre
  reads the volume's middle, wrapped with `frac` into the volume's `[0, 1)`
  domain and blended). Every channel of the volume tiles (`wrap_cell` wraps the
  Worley and value-noise lattices per octave), so no seam crosses a box. It
  accumulates Beer-Lambert transmittance (`transmittance *= exp(-density * dt)`,
  the *only* assignment to `transmittance` inside the loop, so it is
  monotonically non-increasing by construction).
- Integrates the optical depth toward the light (`light_optical_depth`,
  `num_march_steps_to_light` steps from the sample point to the box edge), the
  self-shadowing term.
- Scatters the sun through three Henyey-Greenstein octaves
  (`cloud_sun_scattering`, Wrenninge et al.: each halves energy, optical depth
  and `g`), whose `phase_HG` denominator must SUBTRACT `2*g*cosTheta` so a
  positive `g` peaks forward (toward the sun, `cosTheta = +1`), not away from
  it; plus an ambient term, the sky's mean radiance over the upper and lower
  hemisphere blended by the sample's height in the box (`CloudAmbient`). The
  C++ engine lights it with the sky it draws (see The ambient, below).
- Integrates that in-scattering exactly over the step for albedo 1
  (`transmittance * (1 - exp(-density * dt)) * source`), so a long step cannot
  overshoot.
- Optionally attenuates (never raises) the sun's share by a "powder effect"
  term modelling self-shadowing of dense droplets, over the slider's step
  length, so the adaptive step count does not change it. It must never appear
  on the right-hand side of a `transmittance` assignment.

### The ambient

`clouds_main` passes the eight-argument `march_clouds` a `CloudAmbient` from the
`SceneUBO` (`cloudAmbientTop`/`cloudAmbientBottom`), which `fillSceneUboCloudAmbient`
fills every frame from the sky it draws:

- **The photo**: the cube map's mean radiance over the upper and the lower
  hemisphere, as `third_party/OxidANT/shaders/sky/sky.slang` writes it into the HDR target: each texel
  sRGB-decoded, then through the ACES inverse (`untonemapped`, so post's tonemap
  shows the photo's colour). `SkyBox::loadCubeMap` computes it once per load
  (`cloudAmbientOfCubemap` in `Src/GraphicsEngineVulkan/scene/sky_box/CloudAmbient.hpp`), from at most 64 texels per
  face edge; `+Y` counts toward the top, `-Y` toward the bottom, and a side face's
  rows above its middle toward the top (the middle row toward both). Without faces the
  cube map is the baked analytic sky (`AnalyticSky.hpp`), whose means come out the same way. OxidANT's `CloudAmbient::of_cubemap` is the same average.
- The computed sky: its own means over the directions above and below the horizon (`SkyBaker::light`). The sun
  that lights the clouds is the one the air has dimmed and reddened.
- **Skybox off**: the untonemapped navy, the ACES inverse of `(0, 0, 0.5)` in both
  halves (`cloudAmbientOfDisabledSky`).

Until 2026-11-16 the engine called the seven-argument overload, whose ambient is
OxidANT's analytic sky (`cloud_ambient_analytic_sky`), a bright blue-grey under
either sky. `GoldenRender.CloudsAreLitByTheSkyTheyDraw` lights a dense box by its
ambient alone (sun radiance 0): over the navy it must vanish (the cloud scatters
exactly the radiance it hides), and under the cube map every opaque pixel must lie between
the displayed hemisphere means, which the test computes from the PNGs with the same
function.

`BuildIntegrity.CloudScatteringKeepsItsPhaseSignAndItsMonotonicTransmittance`
pins the phase-function sign and the powder/transmittance separation as
text-shape guards; `GoldenRender.EnablingCloudsChangesTheFrameAndAddsDetail`
is the numerical oracle that covers both, so a regression in either meets a
cheap CI-side text-shape guard and a rendered-pixel check.

## Half resolution

OxidANT's `CloudSettings::half_resolution`, ported (the inspector's Half resolution,
`GUISceneSharedVars::cloud_half_resolution`; on by default since 2026-11-16, owner decision,
as OxidANT's flips with it). The march then
covers a quarter of the pixels:

- **The march** writes `cloudHalfTexture`, `cloudHalfExtent(width)` x `cloudHalfExtent(height)`
  (rounded up, so an odd extent keeps its last column). `clouds_main` takes the half-size
  path when its output is smaller than the scene depth: each texel marches through its own
  centre to the **nearest** depth of the 2x2 pixels it covers (`half_texel_depth`), so a texel
  half over geometry stops at the geometry and carries no cloud from behind it.
- **The upsample** (`cloud_upsample_main`, the registry's `cloud_upsample` stage at
  `RenderStageOrder::CloudUpsample`, 350, between the clouds and the sky; timed as
  `GpuTimedPass::CloudUpsample`, export name `CloudUpsample`) gives each full-size pixel the
  four nearest half texels, weighted bilinearly and by OxidANT's shared
  `cloud_upsample_depth_weight`: 1 where the texel's depth along this pixel's ray matches the
  pixel's own, near 0 across a depth edge. A pixel with no neighbour at its depth, a lone
  sliver, takes the plain bilinear blend. The shader is OxidANT's `fs_upsample` as a compute
  entry over the engine's view-space distances; a local copy of the weight fails
  `BuildIntegrity.CppCloudsMarchThroughTheSharedModule`.

Both targets exist at either setting. The switch rewrites no descriptor and stalls nothing;
the full-size target is what post composites either way. The `clouds` stage times the march
alone at either size, `cloud_upsample` the fill. `Compare-RendererTimings.ps1` treats
`CloudUpsample` as optional: a frame without clouds or at full resolution records none.

Every cloud golden but this section's runs the default, so they grade the half-resolution path
since 2026-11-16 with their thresholds unchanged. Against the full march on aarch64 llvmpipe:
`EnablingCloudsChangesTheFrameAndAddsDetail` adds detail 0.0201 instead of 0.0273 over the
0.0038 baseline, `CloudOffsetMovesTheCloudVolume` finds 48933 and 56379 px instead of 49020
and 56445 (centroids within 0.1 column), `CloudsAreLitByTheSkyTheyDraw` 10 px outside the
hemisphere means instead of 0 (bound 7176), and `CloudsStopAtTheSceneDepth`,
`CloudsStopAtTracedGeometry`, `CloudsCompositeOverTheSkyAsOverGeometry`,
`CloudWindMovesTheNoiseAndRepeatsWithItsPeriod` and `CloudsInFrontOfGeometryCoverItInEveryMode`
keep their exact counts (0 geometry px clouded, 0 off between sky and card, 0 differing at
time 0 and after a period, every card and lit px covered). The full march stays tested here
and in `BuiltInStagesRecordInTheFrameOrder`, which records a frame at either setting.

`GoldenRender.HalfResolutionCloudsKeepOffTheSlabAndCloseToTheFullMarch` renders the box behind
the shadow rig's slab, forward and deferred, at full and at half resolution: the half frame must
leave every slab pixel as without clouds, keep over 95 % of the cloud on the sky within three
pixels of the slab, stay within 0.5 levels of the full march on average with under 0.5 % of the
pixels more than 8 levels off, and match itself across a swapchain recreation; switching back
must restore the full frame bit for bit. Measured on aarch64 llvmpipe (1200 x 768, both paths):
0 slab pixels, the rim kept 1.0004 of its cloud, mean 0.013 levels, 10214 pixels differ and none
by more than 8. A plain bilinear upsample (`depthWeight = w`) fails it: 988 slab pixels clouded,
the rim kept 0.83. A march to the top-left pixel of its block instead of the block's nearest
depth clouds 6 slab pixels and fails too. On the same host the march took 99-101 ms at full
resolution against 25-26 ms at half plus 14-17 ms of upsample, 58 % less in all.

## Resource lifecycle

- **`recreateFrameResources(commandPool, width, height)`** (called from
  `VulkanRenderer` on a swapchain resize or a new render scale, the `clouds` stage's `resize`
  hook) recreates `cloudOutputTexture` and `cloudHalfTexture` at the new scene extent and
  rewrites both in all three sets; the noise volume is content, not a frame resource, and stays
  untouched. Released targets stay released.
- **`createFrameTargets` / `takeFrameTargets`**: the two targets exist only while the clouds draw.
  The renderer's `ensureCloudTargets` makes them and retires them through the `FrameRetireQueue`
  ([the scene targets](post-processing.md#the-scene-targets)). Meanwhile post and the bloom bind the
  HDR target in their place.
- **`shaderHotReload(sharedLayout)`** destroys and recreates all three compute
  pipelines but deliberately does **not** call `dispatchNoiseGeneration`
  again: descriptor sets and both textures stay untouched, so a shader edit
  never regenerates the (expensive, one-shot) noise volume.
- **`cleanUp()`** is idempotent (a `device` null-check guards re-entry) and
  releases both descriptor groups, all three pipeline+layout pairs and all three
  textures.

## Cloud shadows

The clouds shadow the sun in every mode (the CLOUDS section's Cloud shadows, `GUISceneSharedVars::cloud_shadows`,
on by default as OxidANT's). OxidANT's `third_party/OxidANT/shaders/common/cloud_shadow.slang` owns the math for
both renderers.

`Resources/ShadersSlang/compute/cloud_shadow_pass.slang` bakes the optical depth along the sun into a 512² `R32Sfloat`
map over the box's projection (`kCloudShadowExtent`, workgroup `kCloudShadowWorkgroupSize` 16, both pinned by
`BuildIntegrity.CloudShadowBakeTilesTheSharedMap`). Its light march stops at 16 steps. The `cloud_shadow` stage
(order 175, after the punctual shadows) bakes only when the clouds draw, the switch is on and `CloudShadowKey`
changed. The key holds what the bake reads: shape, density, wind offset and sun. It leaves out the light steps,
powder and march steps past 16, which the bake ignores. So the map rebakes every frame the wind blows (the
default), and once for still clouds under a still sun. A bake counts once its frame is submitted, so a dropped
frame's bake runs again.

`Resources/ShadersSlang/common/cloud_shadow_map.slang`'s `scene_cloud_transmittance` reads the map at the shared
set's `CLOUD_SHADOW_BINDING` (14). `SceneUBO::cloudShadow.x` gates it: with the clouds or the switch off, and off
the box's shadow, it is exactly 1. Raster multiplies it into the cascades' visibility inside the strength mix, so
the strength slider lightens cloud shadows too. RT and PT dim the sun by the full transmittance.

The clouds dim the sky's light too, through the same map and gate. `scene_cloud_ambient` scales the raster and
ray-traced ambient (analytic or IBL) by the share of the sky the box covers and the light it loses there;
`scene_cloud_sky` scales a path-traced bounce that misses along its own ray. Diffuse light fades by the two-stream
`1 / (1 + 0.375 tau)`, slower than the sun's `exp(-tau)`, as a cloud scatters most of it onward. An empty box keeps
every pixel.

`recordCloudShadowStage` records a sampled-read -> storage-write barrier before the bake and the reverse after it,
for fragment, compute and, with RT, ray-tracing readers. The path tracer's history key holds the key with the wind
zeroed (`cloudShadowShape`): shape, density, sun and the switch restart the mean, the wind does not.

`GoldenRender.CloudShadowFallsWhereTheBoxBlocksTheSun`, `CloudShadowsDarkenEveryModeAndAnEmptyBoxCastsNone`,
`CloudsDimTheSkysLightUnderThemInEveryMode`,
`AnOpaqueCloudShadowMatchesACascadeShadow`, `CloudShadowRebakesAreFreeOfSyncHazards`,
`CloudShadowRebakesAfterAFrameThatRecordedItWasDropped` and
`CloudShadowWindKeepsThePathTracedMeanAndADensityChangeRestartsIt` cover it.

## Queue ownership and barriers

The noise volume is an **exclusive** (single-queue-family) image, produced
and consumed entirely on the graphics family: `Clouds.cpp` dispatches it on
`device->getGraphicsQueue()` using the graphics command pool passed into
`init()`, never a separate compute queue or a transient pool of its own.
`BuildIntegrity.CloudResourcesAreProducedAndConsumedOnOneQueue` greps both
`Clouds.cpp` and `VulkanDevice.ixx` for the shapes that would reintroduce a
queue-family mismatch: `getComputeQueue()`/`createCommandPool`.

`cloudOutputTexture` is a **single** image, not duplicated per
frame-in-flight, so `VulkanRenderer::record_commands` orders access to it
with two explicit barriers around `clouds.recordComputeCommands`. Both are
`eGeneral` -> `eGeneral` colour barriers recorded by one file-local helper,
`recordGeneralImageBarrier`, and differ only in their stage and access masks:

1. A fragment-shader -> compute-shader barrier *before* the dispatch closes
   the cross-frame write-after-read gap against the *previous* frame's
   post-pass sample of the same image. A pipeline barrier orders against all
   previously submitted commands on the queue, not just the current command
   buffer, so it closes the gap even though the in-flight fence only
   guarantees the submission several frames prior has completed.
2. A compute-shader -> fragment-shader barrier *after* the dispatch orders
   this frame's write before the post pass's read of the same image
   (`PostStage`'s own barrier on the swapchain image only covers
   `eColorAttachmentOutput` -> `eColorAttachmentOutput` and cannot order a
   compute-shader write).

At half resolution the edges move with the writes. `recordCloudsStage` orders the
half target instead: a compute -> compute barrier before the march against the previous
upsample's read, and a compute storage-write -> compute sampled-read barrier after it, for this
frame's upsample. `recordCloudUpsampleStage` then records the two barriers above around its own
dispatch, since it now writes what post reads. `BuildIntegrity.PostKeepsItsSkyAndCloudBarriers`
reads both stages' bodies for them.

The helper names its stages by hand instead of using
`VulkanImage::transitionImageLayout`'s `eGeneral` -> `eGeneral` overload,
which derives both stages from the layout alone: `eAllCommands` ->
`eAllCommands`, a full pipeline stall every frame, for what needs one edge.

The scene depth needs two more edges. A raster depth buffer reaches the
compute read through the barrier that closes its pass (`Rasterizer` and
`DeferredRasterizer::recordCommands`: fragment tests -> compute and fragment
shader sampled reads), and the next frame's clear waits for that read because
the barrier that opens the pass lists the compute stage among its sources. SSAO's prepass depth gets the same edge
from its own opening barrier. `tracedDepth` is single too, so the same helper orders it: the
tracer's write before the clouds' read, and, before the next frame's tracer
writes it again, the previous write and read.

Measured 2026-08-01 with the first barrier in place (RX 9070 XT,
`Invoke-SyncValidation.ps1`, `khronos_validation.validate_sync=true`): no
`SYNC-HAZARD` across `GoldenRender.CloudsAcrossManyFramesDoesNotLoseTheDevice`
(30+ frames with clouds on), nor in the frames the all-maximum case of the GUI
input sweep completed before the path-tracing device loss of that time. The
state before the fix was not measured under sync validation, so the barrier
closes a spec gap, not a hazard seen and then fixed. The Linux lane has
validated the same test on llvmpipe on every push since 2026-10-06
([`gpu-validation.md`](gpu-validation.md) § Synchronization
validation).

## UBO packing

`SceneUboMarshal.hpp`'s `fillSceneUboClouds` (the host packer) and
`volumetric_clouds.slang`'s `cloud_unpack` (the shader-side consumer; `clouds_main`
copies the four `SceneUBO` vectors into its `CloudParams`, and OxidANT's host packs the same
layout) are two hand-written mirrors of the same ten-value layout; the two ambient rows are
`fillSceneUboCloudAmbient`'s, unpacked in `Resources/ShadersSlang/compute/clouds.slang`. The table maps
each GUI control (the CLOUDS section of the inspector's Sky tab, `GUI.cpp`) -> shader field ->
`SceneUBO` field/component; both sides must agree on it.
`BuildIntegrity.CloudUboPackingMatchesTheShaderUnpack` pins the shader half,
field by field, and `BuildIntegrity.CloudsDocTablesMatchTheirSources` pins
this table against that same test's data.

<!-- cloud-ubo:begin -->
| GUI control | Shader field | SceneUBO field |
| --- | --- | --- |
| `March steps` | `cloud.num_march_steps` | `cloudParameters.w` |
| `Light steps` | `cloud.num_march_steps_to_light` | `cloudLightMarch.x` |
| `Density` | `cloud.scale` | `cloudMeshScale.w` |
| `Coverage` | `cloud.threshold` | `cloudMeshOffset.w` |
| `Pillowness` | `cloud.pillowness` | `cloudParameters.x` |
| `Cirrus` | `cloud.cirrus_effect` | `cloudParameters.y` |
| `Powder effect` | `cloud.powder_effect` | `cloudParameters.z` |
| `Scale` | `cloud.radius` | `cloudMeshScale.xyz` |
| `Offset` | `cloud.offset` | `cloudMeshOffset.xyz` |
| `Wind` | `cloud.wind_offset` | `cloudLightMarch.yzw` |
| (skybox) | `ambient.top` | `cloudAmbientTop.xyz` |
| (skybox) | `ambient.bottom` | `cloudAmbientBottom.xyz` |
<!-- cloud-ubo:end -->

`cloudLightMarch.yzw` is the shared module's wind offset (`cloud.wind_offset`,
subtracted from the box-local noise position, so the noise drifts and the box stays):
the inspector's Wind (`GUISceneSharedVars::cloud_wind`, units per second, default
4, 0, 1.5 as OxidANT's) times `RenderSettings::time_seconds`, wrapped in double to
`kCloudNoisePeriod` (256, the coarse noise period, which every finer one divides;
`BuildIntegrity.CloudWindWrapsAtTheNoisePeriod`) by `cloudWindOffset`, so hours of
wind keep float precision. `App::run` sets the time from `glfwGetTime()` each frame;
the tests leave it at 0, where the offset is exactly zero whatever the wind, so the
goldens stay deterministic. `GoldenRender.CloudWindMovesTheNoiseAndRepeatsWithItsPeriod`
renders time 0 against no wind, one time twice, and a time that carries every axis a
whole number of periods; each pair is identical bit for bit, and a time between moves
the cloud.

The CLOUDS switch (and the outliner's eye on Clouds) is not in this table: it gates
`recordComputeCommands`/`clouds_main`'s dispatch and `post.slang`'s
compositing branch through a push constant
(`PushConstantPost::clouds_enabled`), not a `SceneUBO` field.

## Dispatch and clamp constants

`CloudDispatch.hpp` is the single source for every dispatch-grid and
march-step-bound constant shared between `Clouds.cpp`, `SceneUboMarshal.hpp`,
`GUI.cpp`'s slider ranges and the two shaders' own defensive clamps. A shader
must not trust a UBO, so the shared `cloud_unpack` re-clamps both march-step counts on
both sides even though the host already clamped them before packing.

<!-- cloud-constants:begin -->
| Constant | Value | Shader token it pins |
| --- | --- | --- |
| `kNoiseVolumeExtent` | 128 | `volumetric_clouds.slang`'s `NOISE_VOLUME_EXTENT` and the dispatch-grid divisor |
| `kNoiseWorkgroupSize` | 8 | `noise_volume.slang`'s `[numthreads(8, 8, 8)]` |
| `kCloudWorkgroupSize` | 16 | `clouds.slang`'s `[numthreads(16, 16, 1)]`, on both entries |
| `kMinCloudMarchSteps` | 4 | `volumetric_clouds.slang`'s `num_march_steps` floor |
| `kMaxCloudMarchSteps` | 128 | `volumetric_clouds.slang`'s `num_march_steps` clamp, upper bound |
| `kMinCloudLightMarchSteps` | 1 | `volumetric_clouds.slang`'s `num_march_steps_to_light` clamp, lower bound |
| `kMaxCloudLightMarchSteps` | 128 | `volumetric_clouds.slang`'s `num_march_steps_to_light` clamp, upper bound |
<!-- cloud-constants:end -->

`BuildIntegrity.CloudDispatchGridsMatchTheShaderWorkgroupSizes` pins the two
workgroup-size rows against the shaders' `[numthreads(...)]` attributes;
`BuildIntegrity.CloudMarchStepBoundsMatchTheShaderClamps` pins the four
march-step rows against `volumetric_clouds.slang`'s clamp literals; both are mirrored by
`BuildIntegrity.CloudsDocTablesMatchTheirSources` against this table's
values.

## Compositing contract

`clouds_main` writes `float4(cloudColor, 1.0 - transmittance)`: premultiplied
colour, alpha = one minus the accumulated transmittance. `Resources/ShadersSlang/post/post.slang`'s
`fs_main` is the sole consumer. While `pc_post.clouds_enabled` is set, it
composites every pixel in **linear HDR, before the tonemap**, premultiplied-over
the scene: `color = cloud.rgb + scene.rgb * (1 - cloud.a)`.

Since 2026-11-21 the sky is in the scene: `third_party/OxidANT/shaders/sky/sky.slang` fills the HDR target
wherever no surface wrote depth (forward between the opaque and BLEND draws,
deferred after its lighting, ray-traced frames where the primary ray missed),
as the cube map's radiance whose ACES tonemap shows the photo, or the navy's.
The target is opaque everywhere, so a cloud composites over the sky exactly as
over geometry of that radiance. Until then a separate pass drew the sky
untonemapped into the swapchain, and post rebuilt its radiance under the
clouds by sampling the cube map again and inverting ACES. Before that, the sky
got the clouds after the tonemap, through the fixed-function alpha blend:
premultiplied colour multiplied by alpha a second time, in display space, so
thin clouds looked darker over the sky than over geometry.
`GoldenRender.CloudsCompositeOverTheSkyAsOverGeometry` compares one cloud over
the navy sky and over a black card.

## Verification

Every `BuildIntegrity.Cloud*` test named above, the doc-table check included,
is a pure-CPU source-text/constant check: none needs a GPU adapter. The GPU
tests are `GoldenRender.EnablingCloudsChangesTheFrameAndAddsDetail` (the
numerical oracle), `GoldenRender.CloudsAcrossManyFramesDoesNotLoseTheDevice`,
`GoldenRender.CloudOffsetMovesTheCloudVolume` (two 3-unit boxes either side of
the view axis each stay in their half; the other half keeps every pixel),
`GoldenRender.CloudsStopAtTheSceneDepth` (forward and deferred: a box behind
the shadow rig's slab shows around it, never on it),
`GoldenRender.CloudsStopAtTracedGeometry` (the same in RT and PT),
`GoldenRender.CloudsCompositeOverTheSkyAsOverGeometry`,
`GoldenRender.CloudsAreLitByTheSkyTheyDraw` (The ambient, above),
`GoldenRender.HalfResolutionCloudsKeepOffTheSlabAndCloseToTheFullMarch` (Half resolution, above) and
`GoldenRender.CloudsInFrontOfGeometryCoverItInEveryMode`. The last checks the
depth from the other side: a fog-filled box (coverage threshold 0) in front
of the slab and of an unlit green card must change over 90 % of both in
every mode (the card alone in PT, whose lit pixels move by noise), on the
pixels forward's own captures pick out. Measured 100 % in all four; with the
hit distance after the unlit return, RT changed 0 of 6941 card pixels.
