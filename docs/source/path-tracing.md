# Path Tracing

The path-tracing mode after the 2026-07-22 overhaul (commits `27fddfd8` → `81799ea2`).
Everything here is **shipped** behaviour; the PT survey's status is at the end.

## Pipeline shape

One compute kernel, `Resources/ShadersSlang/path_tracing/path_tracing.slang`,
over OxidANT's `third_party/OxidANT/shaders/common/path_integrator.slang`, the path tracer both renderers
run: `trace_path` walks a path over an `ITracedScene`, which this kernel
implements with ray queries (`EnginePathScene`) and OxidANT's tracer over its
compute BVH. A device without ray tracing walks that BVH here too
([below](#without-ray-tracing-hardware)). It is dispatched by `PathTracing::recordCommands` between two image barriers that
move the scene's HDR target (`rgba16f` since the HDR unit, `OUT_IMAGE_BINDING`), the one every mode
and every frame in flight draws into, to `eGeneral` for the compute write and on to
`eShaderReadOnlyOptimal` for the post pass; the first waits out the previous frame's post, bloom and
histogram reads of it. Both sit in the frame's graphics
command buffer, so no queue-family ownership transfer is involved. The post
pass samples that target like any other mode: path tracing replaces the
*lighting*, not the presentation path.

A frame is several dispatches, Rust's `plan()` (`third_party/OxidANT/crates/webgpu_renderer/src/render/tracer/modes/dispatch.rs`)
ported to `planPathTracingDispatches` (`Src/GraphicsEngineVulkan/renderer/PathTracingDispatch.hpp`): 256 px
tiles, and the frame's samples in chunks, so one dispatch traces at most
`kPathTracingDispatchSegments` (4 M) path segments, `max_bounces` per sample.
The chunks run in order, each over every tile, and a compute barrier orders
every dispatch after the one before: a later chunk reads what the earlier one
wrote, and sync validation tracks a storage image whole, so it reports even
disjoint tiles as a write-after-write (wgpu orders Rust's dispatches so
too). At the editor's maxima, 64 paths of 16 bounces, one unplanned dispatch
put about 2,000 rays into every pixel, which can outlast Windows' 2 s TDR; planned, a 1200 x 768 frame is 16 chunks of 4
samples over 15 tiles. At the defaults (8 spp, 8 bounces) a chunk holds the
whole frame's samples, so only the tiles split it. The renderer logs the plan
(`path tracer: N dispatches a frame, up to S samples of B bounces each`)
whenever one of the three changes, and `KATAGLYPHIS_PT_DISPATCH_SEGMENTS=<n>`,
read per frame, lowers the budget for a device whose watchdog is shorter, or
for a test; a value at or above Rust's, zero or not a whole number keeps
Rust's (`pathTracingDispatchBudget`), so it cannot lift a dispatch past it.
The split has a fixed cost per dispatch. Against develop's last run, the heavy
path-traced goldens took 0.98-1.12 times their time on Linux x64's llvmpipe,
where the raster goldens took 1.09 times theirs, and the cheap lone-card ones
1.15-1.33 times; Windows x64's lavapipe showed the same split.

Every sample's radiance and the kernel's output pass through `hdr_safe`
(`third_party/OxidANT/shaders/common/hdr_safe.slang`): radiance past fp16's 65504 would store as +Inf in
the `rgba16f` target, ACES would turn that into NaN, and one NaN sample would
stay in the running mean until the next reset.

A path-traced frame runs neither the raster pass nor the shadow-cascade and
punctual-cube passes: the kernel shades its own visibility, and NEE traces its
own shadow rays. The
RT mode skips both too. For the clouds, which march to the scene depth, the
kernel also traces one ray through each pixel centre and writes that primary
hit's NDC depth to `tracedDepth` (`TRACED_DEPTH_IMAGE_BINDING`, `FAR_DEPTH` on a
miss); see [`clouds.md`](clouds.md). That ray runs only while clouds or debug
lines are on (the push constants' `keeps_depth`, which the renderer sets for
each frame); until 2026-11 every frame paid for it. It is the first
sample's first loop pass (`PathDepth`), not a traversal of its own: each kernel
has one closest-hit and one shadow-ray call site, because SwiftShader inlines a
whole traversal per call site. OxidANT's `cs_path_trace` fell from 8640 to 7443
SPIR-V instructions with it; a call of its own would hold 1446 more.

Rays traverse with `GL_EXT_ray_query` against the RT mode's TLAS;
geometry/material data arrive via buffer-device-address (`ObjectDescription`
→ vertex/index/material-id/material arrays). The record path dispatches only
when a TLAS exists: during the async model load there is nothing to trace
against, and dispatching anyway used to consume never-written descriptor sets.
A playing clip restarts the mean on every frame ([Animation](animation.md)).

Neither the bounce ray nor the NEE shadow ray traces `RAY_FLAG_FORCE_OPAQUE`.
A ray query has no any-hit stage, so glTF MASK and BLEND triangles are tested in
the queries' one candidate loop, `commit_unmasked_candidates`. It asks `alpha_lets_through`, as
`Resources/ShadersSlang/raytracing/raytrace.rahit.slang` does. Both functions are in
`Resources/ShadersSlang/common/alpha_test.slang`.
A candidate triangle is committed with `CommitNonOpaqueTriangleHit()` only when
it stops the ray; not committing is the discard. The shadow ray keeps
`RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH`: it ends the search at the first
*committed* hit, so a triangle the ray passes does not end it early.

## Glass

Both traced modes show what lies behind a glTF BLEND surface, as raster does. OxidANT's
`third_party/OxidANT/shaders/common/blend_chance.slang` decides for both renderers which of them a ray meets. Each
`TracedSegment` carries that choice in `blends`:

| Ray | BLEND surfaces it meets |
| --- | --- |
| A shadow ray of the sun or a lamp, a ray of the [traced shadows and AO](traced-occlusion.md) | Every one, as in the shadow maps (owner, 2026-11-19) |
| The path tracer's camera and bounce rays | Each with the chance of its alpha, `blend_choice(rng, 0u)` |
| The shadow ray of the sky table's sample | The same with `blend_choice(rng, 1u)`, or the two halves of the sky's estimate would not add up |
| The ray tracer's camera ray | Each that raster draws, up to `BLEND_LAYERS` (8) one behind the other |
| The ray that finds a pixel's depth for the clouds and the denoiser | Those that cover more than half |

- The chance is a hash of the ray's choice and the triangle. It is the same in whatever order a traversal finds the
  triangles, so the hardware and the compute hierarchy agree. A scene without glass draws the numbers it drew before.
- A mesh with several places is one object. Its hash takes the TLAS instance as well (`ObjectDescription::many_places`),
  or a ray that passed one pane would pass its twins too. The compute hierarchy copies such a mesh for each place, so
  its noise differs there and its mean does not.
- `ray_traced_pixel` lights each surface, lays it under those before it and goes on behind it. The target holds
  the colour times the share the surfaces cover, and that share as its alpha. The sky pass then fills the rest
  (`PipelineBuilder::setFillUncovered`), so the sky behind glass is the sky beside it, fog included.
- Raster culls the back of glass with one side, so the rays pass it (`blend_faces_away`).
- A BLEND mesh's BLAS is not opaque, and each ray tests the triangles it finds there. Frames of the compute pass split
  into smaller tiles when the scene has such a mesh, since a pixel may light eight surfaces.

`GoldenRender.GlassShowsWhatLiesBehindItInEveryMode`, `...GlassBeforeTheSkyShowsTheDrawnSkyInEveryMode`,
`...TheBackOfOneSidedGlassCoversNothingInEveryMode` and `...GlassThatCoversNothingChangesNoLightButTheSuns` run over
both traversals. `...BlendSlabCastsAnOpaqueShadowInEveryMode` holds the shadow rule.

## Light through glass

A material with `KHR_materials_transmission` is no BLEND surface: its light bends, frost spreads it and a volume absorbs it.

- The path tracer draws between the mirrored lobe and the one that goes through. Next-event estimation reaches a lamp or
  the sun through a surface's own transmitted lobe, and a lamp behind it by the bounce.
- The ray tracer sends a pixel's ray on behind each such surface, up to `BLEND_LAYERS` deep. A pixel that meets frosted
  glass sends eight rays (`GLASS_RAYS`). A ray that ends in the sky takes its colour from `camera_sky.slang`.

Glass casts a coloured shadow in both modes. A shadow ray goes straight on through up to eight surfaces and
keeps what each lets through, what a body absorbs on the way included. The ray does not bend, so there are no caustics. A
BLEND surface, an unlit one, a metal and a ninth pane keep all light. Raster and the
[traced shadows and AO](traced-occlusion.md) of the deferred path keep the whole shadow of glass.

- `light_left` of `path_integrator.slang` walks the way for both modes and both renderers. `SceneShadows` of `traced_hit.slang` tells
  it what a ray met. A ray that meets no glass still ends at its first hit. One that does starts again, from the closest
  surface to the next.
- The path tracer counts each light once. The sun's and the lamps' rays stop at frosted glass, where a bounce finds their
  light. The draws from the sky and from glowing surfaces pass only clear panes that do not bend, no more of them than
  the path has bounces left for, and share that light with the bounces.
- The ray tracer has no bounces, so its shadow rays pass frosted glass too, without a blur. Under a wide pane of roughness
  0.6 it is 18 % brighter than the path tracer.
- In the ray-tracing pipeline the shadow ray has a hit group of its own, `shadow_rchit_main` and `shadow_rahit_main`. Its
  payload brings back the whole hit. Before, it said yes or no.
- `rayTracedRaysPerPixel` counts ten rays for each light in a scene with glass, so the compute pass splits its frames by that.

`goldenRenderGlassShadowSuite.cpp` holds the shadows against the materials' numbers, for the sun, a point and a spot light, and the
draws against the bounces alone. `BothTraversalsTraceTheShadowsOfGlass` compares hardware rays with the compute BVH.

`goldenRenderTransmissionSuite.cpp` holds the four modes against what the extensions say: the tint, the absorption, the
bend, the frost and the sun through a pane.

## Without ray-tracing hardware

A device without ray queries and the ray-tracing pipeline draws both traced modes in compute, over a hierarchy built on
the CPU (`RayTraversal::ComputeBvh`). It needs non-uniform indexing into the texture array and buffer device addresses;
without those both modes stay off, as on a Raspberry Pi 5. The log names the choice in one line. A device with the hardware
keeps it. `KATAGLYPHIS_FORCE_COMPUTE_BVH=1` makes such a device take the compute way, for tests and for an A/B.

- One interface. Shaders ask `IRayTraversal` (`ray_traversal.slang`) for the closest hit or for the first one found (`meets`).
  `ray_queries.slang` answers from the TLAS, `bvh_rays.slang` with OxidANT's `bvh_walk.slang`, which the WebGPU tracer runs
  too. The hit fetch, the BRDF, the lights and the integrator exist once.
- The path tracer is the same source, compiled a second time as `path_tracing_bvh.slang`.
- The ray-traced mode is a compute pass, `ray_traced_bvh.slang`, recorded by `RaytracingCompute`. Its light is
  `ray_traced.slang`, which the closest-hit shader calls as well. A frame splits into tiles like the path tracer's.
- A mesh's hierarchy is built once, on the loader's thread, by `kataglyphis_assets::trace_bvh` behind the bridge. A
  model has one for its still meshes and one for those a clip moves. A triangle takes 48 bytes and about one 32-byte node.
- The scene's hierarchy (`ComputeBvh`) is rebuilt over the instances for every traced frame, in mapped buffers of that
  frame's swapchain image. So a moved model needs no other work.
- A pose moves the vertices on the CPU and refits the moving meshes' hierarchy, only for frames that trace. The
  tree keeps the shape of the file's pose, so a clip that moves parts far apart traces slower.

Limits: a buffer holds at most 1 GiB, about 22 million triangles of one model. A larger model logs an error and no ray hits
it. Moving meshes keep a second copy on the CPU and one per swapchain image. Where two triangles lie in one plane,
the two ways may show different ones.

`GoldenRender.BothTraversalsTraceTheDefaultScene`, `...TraceCutOutsOnMovedInstances`,
`...TraceGlassOnMovedInstances` and `...TraceAPosedModel` draw one scene both ways in both modes. At most 0.1 % of the
ray-traced pixels and 0.5 % of the path-traced ones may lie more than 1 % apart: a ray through the very edge of a
triangle may hit it one way and miss it the other. Every other traced golden runs over the BVH when the variable is set.

## The estimator

Per pixel and frame, `samples_per_pixel` independent paths (GUI slider,
default 8), each up to `max_bounces` segments (GUI slider, default 8).
Changing either slider resets the accumulation (a mean over two different
estimators is biased). Each sample seeds its RNG from the pixel and its
index in the running mean (`path_rng_seed(pixel, accumulated + i)`), so the
tiles and chunks a frame is split into never change which samples a pixel
draws: only the float summation order moves. OxidANT's `traced.slang` seeds
the same way since the 2026-12-01 pin, where it seeded a dispatch from its
first sample's index and let the chunk continue that stream.

- **Primary ray** from OxidANT's `camera_ray_through_pixel`
  (`third_party/OxidANT/shaders/common/camera_ray.slang`) over `clip_to_world(globalUBO)`, the product of
  the precomputed `inv_view` and `inv_projection` (the kernel used to invert
  both matrices *per sample*: 24 4x4 inversions per pixel per frame). It starts
  on the near plane and ends on the far plane, where raster clips (owner
  2026-11-19, as the Rust tracer and this repo's ray-generation shader trace),
  so its `TMin` is 0 and its `TMax` the far plane's distance; every later
  segment takes `TRACE_TMIN`/`TRACE_TMAX`. It is jittered uniformly within the
  pixel's unit square (a box filter) instead of always through the exact centre,
  so `samples_per_pixel` and the temporal running mean anti-alias geometric edges
  rather than just denoise a point-sampled image.
- Texture levels: a ray carries a `RayCone`. The camera's is a quarter of its pixel (`PATH_PIXEL_SHARE`), because
  the paths of a pixel average the rest themselves. A bounce widens it by an eighth of the lobe it was drawn from
  (`PATH_LOBE_SHARE`). The ray tracer, with one ray a pixel, takes the whole pixel and raster's mip bias.
  `GoldenRender.TracedModesReadATextureAsWideAsTheirRays` holds both to raster's far and near checks.
- **Hit**: `traced_surface` (`Resources/ShadersSlang/common/traced_hit.slang`), the one fetch
  `raytrace.rchit.slang` reads too: the albedo (texture, or `material.diffuse` when `textureID` is
  -1, times the vertex colour), metallic and roughness as every raster path
  reads them: the factors times the metallic-roughness texture's B and G
  channels (`resolved_metallic_roughness_over`), the roughness product
  floored at 0.045 like the factor. Until 2026-11 a texel with G = 0 made
  GGX alpha 0, the visible-normal density 0/0 and the sample's weight NaN or
  1e6 times too large. Until 2026-11 only the
  texture branch applied metallic, so `metallic_card.gltf`'s untextured 0.75
  rendered as a dielectric. `KHR_materials_unlit` ends the path at its albedo
  before metallic or a lobe can touch it. Until 2026-11 the metallic multiply
  ran first, which darkened an unlit material with a metallic-roughness
  texture, and with the untextured factor applied, blackened one that omits
  `metallicFactor` (the spec's default is 1). Normals are transformed as
  directions (inverse-transpose via row-multiplying `worldToObject`). The
  triangle's winding picks the side (`CommittedTriangleFrontFace()`, as
  `SV_IsFrontFace` in raster and `HitKind()` in the RT closest-hit): a back
  face negates the interpolated normal, and a normal map's whole frame with it
  (OxidANT's `third_party/OxidANT/shaders/common/gltf_material.slang`). The face normal is the triangle's own, from its
  three positions, turned to oppose the ray. Until 2026-11 both came from the
  interpolated normal, which near a smooth low-poly silhouette faces away from
  a camera the triangle faces. `GoldenRender.TracedHitsTakeTheirSideFromTheTriangleWinding`
  views a card whose vertex normals lean 70 degrees off its +Z winding from
  60 degrees the other way: ray traced must match forward (2.225 both; 0 with
  the side from the vertex normal), an emitter behind the card must add
  nothing to the path-traced card (0.347 either way; 9.71 with the old side
  and bound), and the path-traced card must shade like a flat twin (0.347
  both; 0.110 with the old side alone, 0.237 with the old bound alone). Those
  numbers are the old gradient sky's; since the shared integrator (plan I11)
  a bounce reads the IBL times the Ambient slider, and the card reads 0.124
  alone, beside the emitter and as the flat twin, against a sanity bound of
  0.04 (the controls were not re-measured).
- **The BRDF is raster's**: OxidANT's `brdf.slang`, Lambert times
  `(1 - F)(1 - metallic)` plus the GGX lobe `D G F / (4 n.v n.l)`, with
  `f0 = lerp(ObjMaterial::dielectric, albedo, metallic)`. NEE evaluates `brdf_direct`, raster's
  function, with Epic's Smith remap for analytic lights, `k = (r + 1)^2 / 8`;
  a bounce weights by `brdf_sampled`, the same BRDF with the remap Epic uses
  for sampled light, `k = alpha / 2`. Until 2026-11-16 the bounce took
  `brdf_direct` too, which over-masks a sampled lobe at grazing angles: a
  white metal at roughness 0.3 returned 0.668 of a uniform sky at 60 degrees,
  0.901 now. Until 2026-11 the kernel had no specular lobe, so a metal only
  lost its diffuse share and a glTF material at the default `metallicFactor`
  1 rendered black.
- Clearcoat, sheen and anisotropy lie over that BRDF: `layered_direct` is `brdf_direct` for a material without them.
  `traced_surface` fills the layers in, and the shared integrator picks a bounce among the coat, the fibres and the base.
- **Next-event estimation**: two shadow rays per bounce, one toward a random point of the GUI directional
  light's disk (`drawn_sun_direction`; its middle, without a random number, at Size 0) and one toward a punctual light picked by what each would
  add unshadowed (resampled importance sampling over at most 16 candidates; past
  16 lights each stands for a stretch of them), weighted so the estimate stays
  unbiased; an unoccluded light adds `throughput * layered_direct(n, v, l, ..., radiance)`,
  what forward shades for that hit before its shadows. A third ray goes to a bright part of the sky
  ([below](#light-from-the-bright-parts-of-the-sky)). NEE is the only
  connection to the GUI light; before it, the mode's sole light source was an
  accidental radiance-1 "white furnace" on miss.
- **Bounce**: the sampler (an Owen-scrambled Sobol sequence per pixel), its seed, Russian roulette and the bounce
  are OxidANT's `third_party/OxidANT/shaders/common/path_estimator.slang` (`rng_next`, `path_rng_seed`,
  `russian_roulette_survives`, `sample_bounce`), which the Rust compute path
  tracer imports too, so a fix lands in both. One-sample MIS over the two
  lobes. With probability `p`, the
  Fresnel share of the lobes at `n.v` floored at 0.1 so a dielectric's
  highlight still gets samples, a GGX normal visible from the viewer (Heitz
  2018) reflects the view ray; otherwise the RTIOW cosine sample (normal plus
  a random unit vector, with the degenerate-scatter guard) runs. The
  throughput takes `f n.l / (p pdf_GGX + (1 - p) n.l / pi)`, the balance
  heuristic over the mixture, so either lobe may produce any direction.
  `pdf_GGX` is `D G1(v) / (4 n.v)` with the unfloored NDF and Smith's exact
  G1, the density the sampler draws. Since the 2026-11-15 OxidANT pin,
  `distribution_ggx` floors roughness at `MIN_ROUGHNESS` 0.045 (the
  material floor) and guards its denominator at 1e-20; its old `1e-6` guard
  capped the lobe's peak below roughness 0.154, so a smooth surface reflected
  only part of its light, here as in raster. Since 2026-11-21 the Smith
  remaps floor it too, so below the floor the lobe's masking matches its gain.
  The shading normal orients both lobes, and the face normal
  takes its place when it faces away from the viewer; a direction below it or
  below the triangle ends the path, which keeps a tilted normal map or vertex
  normal from leaking light through the surface. The sampled
  direction is renormalized before it becomes the next segment's
  `rayDirection`: `TMin` and `TMax` are measured in units of that vector's
  length. From the fourth segment on, **Russian
  roulette** terminates low-throughput paths and reweights survivors
  (unbiased).
- **Miss**: ends the path (`path_miss`). A camera ray sees the sky the sky
  pass draws (owner decision 2026-11-19): OxidANT's `drawn_sky`
  (`third_party/OxidANT/shaders/common/drawn_sky.slang`, which `third_party/OxidANT/shaders/sky/sky.slang` draws with): the
  skybox's cube map untonemapped, the computed sky with the sun in it
  (`third_party/OxidANT/shaders/common/sky_view.slang`), or the disabled sky's navy. A
  bounce gets the light the raster's ambient term gets: the baked IBL's
  prefiltered map at its sharpest level, which leaves the photo's sun to NEE
  (OxidANT's `sun_mask.slang`), while the skybox lights the scene
  (`iblParams.x`), the analytic `sky_gradient` otherwise, times the Sun's
  Ambient slider (`dirLight.direction.w`), as Rust's bounce takes its ambient
  strength. Under a photo it finds the sunlit ground too (`skyGround`).
  The fixed 0.35 is gone. The cube map is `SKYBOX_CUBEMAP_BINDING`
  in the ray-tracing set, compute only, and the IBL maps are the scene set's
  `AmbientMaps` bindings, now visible to compute; both stay
  `eShaderReadOnlyOptimal` after their upload or bake. `SKY_VIEW_BINDING` beside
  the cube map is the computed sky's table. The push constants' `sky_mode` names
  the sky (`SkyUniforms.hpp`'s `pickedSkyMode`). Another mode, a new table of the
  computed sky or a moved Ambient restarts the running mean
  (`PathTracingHistoryKey::sky`, the light's direction with the ambient in `.w`).
  The sun's NEE takes the clouds' transmittance ([`clouds.md`](clouds.md#cloud-shadows)). A shape, density,
  sun or switch change restarts the mean, the sun's Size included; the wind does not.

Self-intersection is guarded by a 1e-4 offset along the face normal **and**
ray-query `t_min = 0.001` (matches the RT path).

The editor's **White furnace** row (Rust's, off by default) or
`KATAGLYPHIS_PT_FURNACE=<radiance>` gives every hit one white surface (albedo
1) and replaces both skies with a uniform environment, radiance 1 for the row
and `<radiance>` for the variable, with no next-event estimation (a furnace
has no lights, in both renderers); the shader gates on
`pc_ray.clearColor.w > 0.5`. `KATAGLYPHIS_PT_FURNACE_METALLIC` (default 0) and
`KATAGLYPHIS_PT_FURNACE_ROUGHNESS` (default 0.5, clamped to
`material_roughness`'s 0.045 floor) pick that surface, through the push
constants' `furnace_metallic` and `furnace_roughness`; the defaults are Rust's
`FurnaceSettings`, and a value that is not finite falls back to them, as
Rust's `clamped()` heals one. `resolvePathTracingFurnace` reads all three
every frame, not cached, so several tests sharing one process each see their
own setting, and the result is part of the history key.

A single-scatter microfacet lobe returns only its directional albedo `E(mu)`
of the sky: Schlick-GGX Smith masks at grazing angles, and at roughness 1 half
the microfacets reflect below the horizon. Since 2026-11-21 (plan N1)
OxidANT's `brdf.slang` adds back the light the lobe loses to multiple
scattering (Turquin 2019): the specular term gains `1 + f0 (1 / E_ss - 1)`
and the diffuse term takes `1 - E_spec(mu)` instead of `1 - F`, so a white
surface returns the whole sky at every roughness and angle
([`shader-sharing.md`](shader-sharing.md)). The goldens' quadrature,
`white_single_scatter_albedo` (`GoldenMetrics.hpp`: `brdf_sampled`'s lobe in
2048 x 128 cells of equal probability, a `1 - F` diffuse), is what OxidANT's
fit of `E_ss` reproduces; the goldens only log it now. What a lone card
returns after one bounce, 2026-11-21 on aarch64 llvmpipe:

| Surface | Roughness | `mu` | Single scatter | Measured |
| --- | --- | --- | --- | --- |
| metal | 0.3 | 1 | 0.9875 | 0.9997 |
| metal | 0.3 | 0.5 | 0.9012 | 0.9998 |
| metal | 0.7 | 1 | 0.6710 | 0.9978 |
| metal | 0.7 | 0.5 | 0.6123 | 0.9982 |
| metal | 1 | 1 | 0.3069 | 0.9978 |
| metal | 1 | 0.5 | 0.4091 | 0.9974 |
| dielectric | 0.5 | 1 | 0.9958 | 0.9996 |
| dielectric | 0.5 | 0.5 | 1.0029 | 0.9996 |
| dielectric | 0.25 | 1 | 0.9997 | 1.0002 |
| dielectric | 0.25 | 0.5 | 1.0218 | 0.9996 |

The oracles, all in linear radiance from the HDR target:
`GoldenRender.PathTracingPassesTheWhiteMetalFurnaceTest` (the metal rows) and
`GoldenRender.PathTracingPassesTheWhiteFurnaceTest` (the dielectric rows),
each within 0.01 of 1, then the dielectric at roughness 0.5 on the shadow rig,
where 16 bounces compound any per-bounce error. From 2026-11-16 to 2026-11-21
the rig ran at roughness 0.8, where the single-scatter `E(mu)` stays below 1
for every `mu` and so capped the mean; with the gain every
roughness returns 1, and it is back at 0.5 (owner decision 2026-11-21).
It measures 0.9997 and must stay in 0.994-1.005, which a furnace albedo of
0.99 (0.9889) or 1.01 (1.0106) leaves
([`gpu-golden-testing.md`](gpu-golden-testing.md)).

## Temporal accumulation

The kernel folds each sample's index in the mean into the RNG seed (without
it, every frame drew bit-identical samples) and keeps a running mean in a
dedicated `rgba32f` history image (`ACCUMULATION_IMAGE_BINDING`): full float,
because averaging in the output target (`rgba8` before the HDR unit) would
quantize and stall after a few frames. The mean counts samples, not frames, as
Rust's `Accumulation` does: a dispatch adds its `samples` to the `accumulated`
a pixel held, `(previous * accumulated + sum) / (accumulated + samples)`, and
0 overwrites. The editor's **Accumulated** row shows that count
(`RendererFeedback::pathTracingAccumulatedSamples`), and **Restart
accumulation** (`pathTracingRestartRequested`, spent by
`applyRendererFeedback`) sets it to 0. There is exactly **one** history image,
deliberately not per swapchain image. It exists only while path tracing draws.
A new one starts the mean over. So does a look at another mode. A compute→compute barrier orders each
frame's read-modify-write against the previous frame's dispatch across command
buffers.

The history resets whenever its premises die:

| Trigger | Where |
| --- | --- |
| Camera moved or projection changed (view and projection compare: FOV, docks, F1) | `PathTracingHistoryKey`, PT branch of `recordRaytracingOrPathTracing` |
| Light direction, colour or radiance changed | same |
| Quality sliders or the firefly clamp changed (different estimator = biased mean) | same |
| "Sample the sky" or "Sample glowing surfaces" switched (the mean is the same, but its noise is not) | same |
| White furnace toggled, or its radiance or surface changed | same |
| The editor's Restart accumulation | `updateStateDueToUserInput` |
| Swapchain resize or a new render scale (extent-sized image is recreated) | `recreateSwapChain`, `applyRenderScale` |
| AS rebuilt - model load or reload | `updateRaytracingDescriptorSets` |
| GUI transform moved the traced world (the TLAS updates in place, so no descriptor changes) | `handleModelTransformChange` |

F12's shot has a size of its own, so it cannot take the screen's history: `renderScreenshot` sets that aside,
accumulates as many samples a pixel as it holds in one of the shot's size, and hands it back. `render_core::shot` counts
the frames for both renderers, 64 at most, as the editor waits for them. `GoldenRender.APathTracedShotHasTheScreensSamples`
and `F12KeepsThePathTracedMeanOnScreen` cover both halves.

### Reference pictures

"Stop at" (`pathTracingTargetSamples`, 0 = never) ends a mean: `render_core::path_target`'s `frame_samples` gives the
last frame only what is left, and later ones nothing. The plan is then one dispatch without samples. It copies the mean
to the output and leaves the history alone. If the clouds read the traced depth, it also traces the one path that finds
it. The target is no part of the history key, so raising it goes on with the same mean.

"Firefly clamp" (`pathTracingClampSample`, 0 = off) scales a brighter sample down to the limit before it enters the
mean. That removes light, so a reference picture leaves it off. A change starts the mean over.

"Lens radius" and "Focus distance" give depth of field (`thin_lens.slang`). The lens lies in the near plane, and the focus
is measured from there. A radius of 0 is the pinhole of before, sample for sample. The clouds' depth stays the pinhole's.

"Denoise" (`pathTracingDenoise`, off by default) filters the picture while its mean is young. OxidANT's `denoise.slang`
does it for both renderers, spatiotemporal variance-guided filtering. The kernel leaves three pictures in one storage
buffer (`DENOISE_TRACED_BINDING`): the mean with its depth, the first hits' albedo and their normals. `DenoiseStage`
joins them with what the last view held of the same surfaces and filters along the surfaces in five passes. One more draws
the pixels at edges back to their own mean, and the result goes to the HDR target. The raw mean stays in the history image.
A camera move alone keeps the last view (`onlyTheCameraMoved`), whose random numbers the new one goes on with. The
stage's buffers take 96 bytes a pixel and exist only while it runs. Where the device cannot bind them whole
(`maxStorageBufferRange`), the raw mean shows and the log says so.

### Light from the bright parts of the sky

"Sample the sky" (`pathTracingSampleSky`, on by default) lets each surface ask the bright parts of the sky for light, which
a bounce finds only by chance. The picture stays the same, with less noise. OxidANT's
`third_party/OxidANT/shaders/common/sky_table.slang` does it for both renderers, over a cube map of 64 by 64 cells a face.
A cell counts as far as it outshines three times the sky's mean, so an even sky has none and draws no numbers.

- The cells come from OxidANT's CPU code (`kataglyphis_assets::sky_table`), over the bridge. `ComputedSky` gives those
  of its last sky, `SkyBox` those of the loaded photo without its sun, over the sunlit ground. The analytic sky has none.
- `SkyCells` keeps them until the sky is another: another computed sky, or another light on the ground under a photo.
  Only a path-traced frame asks for them, and none in the furnace or without ambient light or baked maps.
- The `sky_bake` stage copies new cells into a texture before the frame's rays (`UploadedTable`, which holds the computed
  sky's table too). Nothing waits for the device. The shader reads them at `SKY_CELLS_BINDING` and turns them by
  `iblParams.z`, as `bounce_sky` turns the maps.
- The push constants' `sky_table_edge` is 0 for a frame without cells. Its paths are then those without the switch, number for
  number. Hardware rays and the compute BVH share all of this.

### Light from glowing surfaces

"Sample glowing surfaces" (`pathTracingSampleEmitters`, on by default) does the same for lamps and other surfaces that glow.
OxidANT's `third_party/OxidANT/shaders/common/emitters.slang` picks a glowing mesh by the light it sends into the scene, then
one of its triangles, then an even point on it. A bounce that meets the lamp shares its light with the draw.

- The parse weighs each mesh's glowing triangles (`kataglyphis_assets::glowing`). They come over the bridge as
  `GltfModel::emitter_cells`, and the model keeps them (`ModelEmitters`).
- `SceneEmitters` places the meshes where the models stand, one record a place, by OxidANT's `emitter_table`. It works for
  path-traced frames only and writes an image's buffers when a model or a transform is another.
- A hit finds its place by its object and its TLAS instance. A mesh of the compute BVH stands at one place, as the parse bakes
  the copies.
- `scene_emitters.slang` reads a triangle's corners from the mesh itself, posed or not. So a clip needs no new weights: the
  shares are those of the file's pose, and the density counts the size a triangle has now. Levels of detail do not matter,
  since rays always meet the full mesh.
- The push constants' `emitter_places` is 0 where nothing glows, in the furnace and with the switch off. Those paths are the
  ones of before, number for number.

Limits: a model draws from its 262,144 strongest triangles. A block-compressed emissive picture counts as white in the weights,
which costs noise and moves no mean. Two triangles in one place are left to the bounces, but only within a model: a lamp
loaded twice in one place is too bright.

On an RTX 2080, LanternMarket at 1920x1080 with 2 samples and 4 bounces took:

| Traversal | Ray traced | Path traced, lamps by chance | Path traced, lamps drawn |
| --- | --- | --- | --- |
| Hardware rays | 11 ms | 58 ms | 78 ms |
| Compute BVH | 21 ms | 141 ms | 197 ms |

With the file's point and spot lights taken out, the draw cut the error by 40 %. Samples alone need 2.8 times as
many for that, and the draw takes a third more time. With the lights in, it cut 8 %: a bounce that lands beside a point light is a bright speck, and no draw
reaches it.

"Save as .hdr" works in any mode. It writes the scene target before exposure and tonemap, beside the F12 screenshots.
OxidANT's `assets::hdr_export` encodes it. EXR is left out: it needs a new crate, and the bridge's budget is full.

The AS-rebuild trigger was found the hard way: without it, the mean kept
blending frames of the *half-loaded* scene until the camera happened to move,
and that healing motion mimicked convergence well enough to make a naive
golden pass with per-frame sampling disabled.

## Verification

<!-- pt-goldens: PathTracingAccumulatesAndConverges, PathTracingAntiAliasesGeometricEdges, PathTracingRespondsToTheDirectionalLight, PathTracingHonorsTheQualityControls, PathTracingHonorsTheUntexturedMetallicFactor, RaytracedWorldFollowsTheModelTransform, PathTracingPassesTheWhiteFurnaceTest, PathTracingPassesTheWhiteMetalFurnaceTest, PathTracingFloorsAZeroRoughnessTexel, RaytracedLargeMeshDoesNotLoseTheDevice, RaytracedShadowsAreDarkerThanLitGround, PathTracingSplitsAFrameWithoutChangingItsMean, PathTracingRestartAndTheFurnaceFollowTheEditor, PathTracingStopsAtItsTargetAndSavesTheMeanAsHdr, PathTracingBlursACardOffTheLensesFocus, PathTracingDenoisesAYoungMeanAndLeavesAGrownOneAlone, PathTracingKeepsTheLastViewsLightWhileTheCameraMoves, PathTracingRestartsWhenATransformUpdatesTheTlasInTheFrame, PathTracingRebuildsAMissingTlasOnAMove, PathTracingStartsAgainWithTheDenoiserAfterTheRayTracer -->

Nineteen PT- and RT-facing goldens in `Test/commit/VulkanEngine/goldenRenderTracingSuite.cpp`,
each red/green-proven against the pre-fix shader. Numbers are post-HDR: before
the HDR unit, lit surfaces clamped at the UNORM ceiling (186 after tonemap)
and hid most of every light response; lifting it widened several margins
dramatically.

- `PathTracingAccumulatesAndConverges` - consecutive-frame changed-pixel
  fraction in a GUI-free crop: 7.6e-3 early, 3.1e-5 late; the
  frame-invariant seed measures exactly 0 early and fails.
- `PathTracingAntiAliasesGeometricEdges` - the shadow rig's slab against the
  sky, under a sun of radiance 10 (at the default 5 the slab's top stands off
  the sky in 61 of 312 columns, too few for the oracle): a jittered,
  accumulated primary ray blends that edge in 312 of 312 columns, a
  pixel-centre-only kernel in none, so it fails. The oracle, and
  why every edge in the crop stopped being it on 2026-10-12:
  `gpu-golden-testing.md` § The riscv64 light variant.
- `PathTracingRespondsToTheDirectionalLight` - the default radiance vs 0 on
  the shadow rig: swung fraction 0.751 at radiance 10, 0.748 at the default 5
  since 2026-11-23 (0.027 pre-HDR - the ceiling hid three quarters of the
  response) vs exactly 0 for the pre-NEE kernel.
- `PathTracingHonorsTheQualityControls` - bounce cap 8 vs 1 swings 0.255
  (all indirect sky light vanishes); hardcoded-bounds kernel: 7.3e-5.
- `PathTracingHonorsTheUntexturedMetallicFactor` - `metallic_card.gltf`
  (metallicFactor 0.75, no metallic-roughness texture) beside its dielectric
  twin, mirrored about the view axis at 2 spp and 2 bounces, read as linear
  radiance from the HDR target: the metal must return under 0.9 of the
  dielectric. Measured 1.402 against 1.701 (0.824) since the multiple-scattering
  gain gave the rough metal most of its lobe back (0.634 against 1.817 before,
  under a bound of 0.8); a kernel that never reads the metallicFactor lights
  both alike (1.700 against 1.701), as the texture-gated one did (1.816).
- `RaytracedWorldFollowsTheModelTransform` - a GUI move must change the
  traced image: 0.397 vs exactly 0 on a stale TLAS.
- `PathTracingPassesTheWhiteFurnaceTest` - a white dielectric on a lone card
  must return 1 of a uniform sky within 0.01 (the dielectric rows above),
  then the shadow rig at roughness 0.5 and 16 bounces must average
  0.994-1.005 with over 98% of its pixels within ±0.1 of the sky's 1
  (measured 0.9997, 99.9995 % within; a furnace albedo of 0.99 gives 0.9889
  and 1.01 gives 1.0106, both failing). With `brdf.slang`'s diffuse back on
  `1 - F` the card at roughness 0.25, `mu` 0.5 returns 1.0218 and the rig
  1.0198, both failing. The controls below were
  measured on the rig at roughness 0.5 against the earlier bounds 0.98-1.002,
  each failing: a mixture density
  that weights the lobes 50/50 instead of by the selection chance (card
  1.114-1.605, rig 1.280), one at 1.5 times the selection chance (card
  1.007-1.034, rig 1.084), a visible-normal density with `1 / (2 n.v)` for
  `1 / (4 n.v)` (card 0.914-0.965, rig 0.876), and a 1.5 % gain on every
  bounce (card 1.005-1.018, rig 1.011). Until 2026-11-15 the test graded the
  rig's tonemapped frame (mean 225.6-237.6, 98 % within ±6 of 231.6); its
  uniformity check caught the first three, but the 1.5 % gain passed at 232.0.
  A card the rays miss shows the sky's 1 as well, so each view first renders
  one segment (`pathTracingMaxBounces` 1: a hit stays black, a miss shows the
  sky) and its centre square must stay below 0.01 (measured 0), and the rig's
  crop must be at least half covered there (measured 0.748). Turned away from
  the card the views read 1 there and fail, while the card checks read 1 and
  pass; with the camera looking straight up the rig covers none of the crop.
- `PathTracingPassesTheWhiteMetalFurnaceTest` - a white metal on a lone card
  at roughness 0.3, 0.7 and 1 must return 1 of a uniform sky within 0.01 (the
  table above). With `multiscatter_gain` returning 1 the cards fall to their
  single scatter (0.9873, 0.9009, 0.6695, 0.6112, 0.3062, 0.4081) and fail,
  while the dielectric furnace still passes. With the sampling density
  missing Smith's G1, roughness 0.7 at `mu` 0.5 returned 0.452 against the
  single scatter's 0.524 (2026-11-16), and failed. The same one-segment frame
  first proves the card under both views' centre square.
- `PathTracingFloorsAZeroRoughnessTexel` - a white dielectric whose
  metallic-roughness texel has G = 0 beside one at the 0.045 floor, at 2 spp
  and 2 bounces: the two radiances must agree within 3%. Measured 1.4305
  against 1.4317; without the floor on the product the G = 0 card averages
  6409 (the 0/0 density meets `max(pdf, 1e-6)`), and fails.
- `RaytracedLargeMeshDoesNotLoseTheDevice` - the RT pipeline must survive
  10 frames against the shipped large dinosaur-mesh debug scene; it scopes the
  `VK_ERROR_DEVICE_LOST` the PT reproducer hit on the same mesh to
  `path_tracing.slang`/`RayQuery` rather than the shared vertex-upload/BDA
  path (`gpu-golden-testing.md` § Known issue: path tracing
  on the large dinosaur mesh, BACKLOG.md).
- `RaytracedShadowsAreDarkerThanLitGround` - the RT closest-hit path, not
  PT: on the shadow rig, with the Ambient at 0, the darkest decile of a
  GUI-free crop must stay under 5% of the brightest decile's luminance.
  Measured 0 vs 244 with the fix, 41.6 vs 248 when `raytrace.rchit.slang`
  seeds its payload with the unlit albedo (`e852ac99`); the sky's ambient,
  which the closest-hit shader adds since 2026-11-23, gives 43.4 vs 229 at
  the default 0.35, so the test zeroes it.
- `PathTracingSplitsAFrameWithoutChangingItsMean` - a lone card at 4 spp and
  2 bounces, 12 samples per pixel after a restart, once at the default budget
  (15 dispatches a frame, all four samples in each) and once at one sample of
  a tile per dispatch (`KATAGLYPHIS_PT_DISPATCH_SEGMENTS`, 60 dispatches): the
  log must name the warm-up's plan at one bounce, the whole frame's and the
  split frame's, each once, and the HDR frames must agree within 1 % per
  channel and 1e-4 on average. Measured 9.7e-4 at most, one half-float step,
  and 3.9e-8 on average. Seeding a dispatch from its first sample and
  continuing that stream through the chunk, as Rust does, gives 0.745 and
  0.027, a chunk that counts no earlier chunk's samples 0.897 and 0.029, and
  a plan log keyed without the bounces drops the second line; each fails.
- `PathTracingRestartAndTheFurnaceFollowTheEditor` - Restart accumulation must
  leave one frame's samples in the count and repeat the first frame after a
  reset bit for bit (measured 0; four samples move it 0.030 on average), and
  the White furnace toggle must restart the mean and show its sky of 1 in a
  corner the card leaves (exactly 1, against (0.070, 0.102, 0.161) without
  it), match `KATAGLYPHIS_PT_FURNACE=1` bit for bit, and give the scene back
  when it is off. Each break fails it: a Restart that resets nothing
  leaves 5 samples after it and a frame 0.935 away from the first; a key
  without the toggle keeps 2 samples across it both ways, its corner then
  0.53-0.58 instead of 1. With the Sun on,
  one segment in the furnace leaves the card black.
- `PathTracingRestartsWhenATransformUpdatesTheTlasInTheFrame` - a GUI move of
  the shadow rig at 1 spp must update the TLAS in the next frame's command
  buffer (one update, no build, no device drain, no validation error) and leave
  that frame's one sample in the count, then 1 + 3 after three more. Without
  the explicit restart the count runs on (10, then 13); the old path, a drain
  and a TLAS build, fails the three counters.
- `PathTracingRebuildsAMissingTlasOnAMove` - a move after the TLAS is dropped (a test
  seam, as a `createTLAS` that failed past its release leaves it) must take the
  full refresh: one build, no update, a count of 1. Queued as a light-row update
  alone, as the first C7 cut did, it built nothing.

Eight more goldens cover the kernel without the `PathTracing` prefix the
marker counts: `PathTracedMetalCardReflectsTheSkyAndTheSun` (a white metal at
roughness 0.3 mirrors the sky at 200 luma, 219 under the old gradient, and,
tilted halfway to the sun, a white highlight; without the lobe 0 and 71),
`PathTracedMirrorReflectsTheSkyboxItDraws` (a white metal card at the
roughness floor, sun off, Ambient 0.35: with the skybox off it returns the
analytic sky along each crop pixel's reflected ray times the Ambient, within
5 % plus 0.002, measured (0.1859, 0.2098, 0.2447) against (0.1863, 0.2102,
0.2452); with it on, the Ambient times the sky the raster draws behind the
camera in HDR, within 8 % plus 0.002, measured (0.0767, 0.0792, 0.0856)
against (0.0768, 0.0792, 0.0855); at Ambient 0.7 twice that within 5 %,
measured (0.1534, 0.1583, 0.1712) on aarch64 llvmpipe; the fixed 0.35 fails
the last, the navy the first),
`PathTracedCameraMissShowsTheDrawnSky` (facing away from a card, the crop's
path-traced HDR mean matches forward's within 2 % plus 0.002, skybox on
(0.1593, 0.2069, 0.2918) and off (0, 0, 0.3562), forward's to four digits; the
old half-intensity gradient fails both),
`PathTracedUnlitCardKeepsItsAlbedo` (an unlit card's HDR value matches
forward's to 0.01; metallic first gave 0),
`HdrTargetStaysBelowTheHalfFloatMaximum`,
`NormalMappedBackFaceFlipsItsWholeTangentFrame` and
`MirroredModelKeepsItsWindingAndNormalMapRelief` (all four modes; a mirrored
instance's bitangent follows the determinant's sign), and
`ReloadedModelIsVisibleInPathTracing`, which reloads the dielectric
`cube_textured.gltf` and finds its green and magenta checker: the metal card
it reloaded before went black without a lobe, and the frame still changed,
because the shadow rig vanished.

Five goldens in `goldenRenderSkySuite.cpp` cover the sky's table, each picture with the switch against one without it:

- `TheSkyTableQuietsASmallBrightPatchAndKeepsTheMean`: ten times less noise on plastic and four times less on rough metal
  under a patch of 3 degrees, and one mean under a wider one, within four standard errors.
- `TheSkyTableTurnsWithTheSky`: the same where the photo's sun turns the sky by a quarter.
- `TheSkyTableKeepsTheMeanOverSeveralBounces`: past the shadow rig's box, over a sunlit ground.
- `NothingChangesWhereTheSkyTableHasNoPart`: one segment, the furnace, no ambient light and a hidden skybox, equal to the bit.
- `TheSkyTableFollowsTheSkyThatShows`: a low sun's glow, and each sky's own cells in the first frame after a switch.

Six goldens cover the glowing surfaces, five in `goldenRenderEmitterSuite.cpp`:

- `DrawingASmallLampQuietsAWallAndKeepsItsMean`: a fifth of the noise under a lamp a tenth across, and one mean under a wide one.
- `ALampOfAnyMaterialAndPlaceSendsWhatABounceFinds`: cut-outs, glass, and one mesh turned, mirrored and stretched.
- `LampsAreDrawnWhereTheirModelsStand`: lamps in added models, one of them mirrored, and a moved model before them.
- `APosedLampIsDrawnWhereItsClipPutsIt`: skinned, morphed, moved and mirrored lamps of a clip.
- `NothingChangesWhereTheLampDrawsHaveNoPart`: one segment, the furnace and a scene without a lamp, equal to the bit.
- `BothTraversalsDrawTheSameLamps` (`goldenRenderTraversalSuite.cpp`): hardware rays and the compute BVH draw one picture.

The instrument cautions these goldens were built on are in
[`golden-tests-writing.md`](golden-tests-writing.md).

Editing the kernel needs no C++ rebuild: the Slang compile script regenerates
the `.spv` and the engine loads it at startup.
`scripts/windows/Build-SlangShaders.ps1` is the build/CI path.

## Open work (BACKLOG, "PT survey" section)

None: all 11 items of the 2026-07-22 PT survey are resolved (`8cf33378`).
The last, RNG decorrelation (item 11), closed as a measured null result:
lag-1 autocorrelation of the depth-2 noise field is -0.012 (lag-16: +0.015),
because the LCG pre-step plus the PCG output hash already decorrelated
adjacent linear seeds. Now each pixel scrambles its own Sobol sequence. `PathTracingAccumulatesAndConverges` logs both lags,
unasserted, so a future seed change shows its noise character.
