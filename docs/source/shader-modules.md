# Shared shader modules

The Slang modules under `common/` that entry points import and never emit directly. Which entry point imports which is the table in [shader sharing](shader-sharing.md).

- `third_party/OxidANT/shaders/common/aces.slang` — ACES filmic tonemap (Narkowicz 2015), its inverse
  `aces_tonemap_inverse` (the sky's photo faces enter as the radiance whose
  tonemap shows them) and the exact IEC 61966-2-1 sRGB encode. The five
  coefficients are `ACES_A` to `ACES_E`; `CloudAmbient.hpp`'s CPU tonemap takes
  `kAcesCoefficients`, which `BuildIntegrity.CloudAmbientAcesCurveIsAcesSlangs`
  holds to them. The inverse and the cube average are OxidANT's `render_core::color` and `render_core::clouds`.
- `third_party/OxidANT/shaders/common/sky_visibility.slang` — how much of the sky, the ground and lit surfaces a place
  sees, off the grid OxidANT bakes per scene. `ambient_maps.slang` reads it for
  the raster and ray-traced ambient term.
- `third_party/OxidANT/shaders/common/debug_view.slang` — what a [debug view](debug-views.md) shows of a surface
  (`debug_view_color`), and the wireframe's two colours. `Resources/ShadersSlang/common/scene_debug.slang` hands it the
  view, the depth reach and the cascade out of the SceneUBO, for both raster paths.
- `third_party/OxidANT/shaders/common/color_lut.slang` — a `.cube` table's grade over the tonemapped picture, for both
  post passes ([post-processing](post-processing.md#the-colour-table)).
- `third_party/OxidANT/shaders/common/tonemappers.slang` — the tonemapper both post passes pick,
  `apply_tonemapper` over ACES, Khronos PBR Neutral and AgX (`TONEMAPPER_*`, the editors' order). `encode_display` is the sRGB encode with the 8x8 Bayer
  dither after it. `srgb_to_linear` undoes it for the Rust renderer's sRGB
  targets. The photo sky stays `aces_tonemap_inverse`'s under every pick
  ([`post-processing.md`](post-processing.md#the-tonemap-and-the-dither)).
- `third_party/OxidANT/shaders/common/ambient.slang` (OxidANT's) — the sky's share of a surface's light. `ambient_split_sum` (an irradiance and a reflection by
  `brdf_direct`'s compensated albedo) and `analytic_ambient` (`sky_model`'s
  hemisphere irradiance and its reflected gradient, blurred towards it by
  roughness squared; no sun disk, since `brdf_direct`'s lobe carries the sun
  and must stay in its shadow). `sky_ambient<M : IAmbientMaps>` takes the split sum from a renderer's baked maps when it has them, else
  `analytic_ambient`. Here `rasterizer`, `deferred` and `raytrace.rchit` add it
  after the sun's shadow through `Resources/ShadersSlang/common/ambient_maps.slang`'s
  `scene_sky_ambient`, which calls `layered_ambient`, over `AmbientMaps`'s bake of the drawn skybox, scaled by `dirLight.direction.w` (the Sky tab's Ambient slider) and the
  occlusion map. The bake is OxidANT's `ibl.slang`: `fs_skybox_to_cube` untonemaps
  the faces as `sky.slang` draws them, without the sun `fs_find_sun` finds in them.
  OxidANT's `third_party/OxidANT/shaders/common/sun_mask.slang` caps 10 degrees around
  the sun at the 12-degree ring and fades the cap out by the ring, so the
  directional Sun alone lights with it. A photo's own ground is dark, so OxidANT's `ground_light` puts one of albedo 0.3
  under it, lit by the scene's Sun (`SceneUBO::skyGround`), as the computed sky has one.
  A switched-off skybox lights with the analytic sky. In
  OxidANT `forward_lighting.slang` and the tracer's `trace_shading.slang` call
  it over their own maps. The path tracers get the sky through their bounces'
  misses. Both.
- `third_party/OxidANT/shaders/common/constants.slang` — `PI` and `MIN_ROUGHNESS` (0.045), for `brdf`,
  `path_estimator`, `volumetric_clouds`, `material_rules.slang` and the path
  tracer's furnace card. Both.
- `third_party/OxidANT/shaders/common/camera_ray.slang` — the camera's ray. `camera_ray(clip_to_world, ndc)` unprojects the near and far plane, so a traced camera ray starts on the
  near plane, where raster clips, with the far plane as its length. `camera_ray_through_pixel` takes a pixel through
  `fullscreen_uv_to_ndc`. Here `raytrace.rgen`, `path_tracing` (the camera and
  cloud-depth rays) and `compute/clouds` (its direction; the march starts at the
  eye), over `scene_types.slang`'s `clip_to_world(GlobalUBO)`, the product of the
  two inverses the UBO carries. In OxidANT the tracer, the sky and the cloud
  march. Both.
- `third_party/OxidANT/shaders/common/scene_depth.slang` — the camera's depth, reversed: `NEAR_DEPTH` 1 on the near plane
  and `FAR_DEPTH` 0 on the far one, which a cleared buffer and a traced miss hold. A float is finest near 0, where the
  projection crowds the distance. `Src/GraphicsEngineVulkan/common/SceneDepth.hpp` includes the same file and names the
  passes' depth tests, `kNearer` and `kNearerOrLevel`; the projection is `render_core::lens`, through the bridge. Shadow
  maps keep 0 at the light. Both.
- `third_party/OxidANT/shaders/common/trace_constants.slang` — every secondary ray's bounds:
  `TRACE_TMIN` 0.001, `TRACE_TMAX` 10000, `TRACE_SURFACE_OFFSET` 0.0001 along
  the face normal, and `TRACE_LIGHT_SPAN` (1 - 1e-4), where a punctual light's
  shadow ray stops. `raytrace.rgen`, `raytrace.rchit`, `path_tracing` and
  OxidANT's tracer. Both.
- `third_party/OxidANT/shaders/common/brdf.slang` — the Epic Games / Unreal 4 microfacet PBR model
  (`distribution_ggx`, `geometry_smith_k`, `fresnel_schlick`, `brdf_direct`),
  used by both renderers' forward/RT shading and next-event estimation. `brdf_sampled` is the same BRDF with Epic's Smith remap for sampled light
  (`k = alpha / 2` instead of the analytic `(r + 1)^2 / 8`). Both path tracers' bounces weight by it. Both compensate the GGX lobe's lost multiple
  scattering (Turquin 2019). `multiscatter_gain` scales the specular term by
  `1 + f0 (1 / E_ss - 1)`. The diffuse term takes `1 - specular_albedo`
  (E_spec(mu)) instead of `1 - F`, times `1 - metallic`, so a white surface
  returns all of a uniform sky. `ggx_energy` reads E_ss, split by Fresnel,
  from `third_party/OxidANT/shaders/common/brdf_energy_fit.slang`, a generated 14 x 14 cubic B-spline
  fitted to `brdf_sampled`'s single-scatter albedo. Both remaps take it. A
  shading point evaluates it once, `ggx_energy(dot(n, v), roughness)`, and hands
  it to `brdf_direct`, `brdf_sampled`, `brdf_smith_k` and `sample_bounce` as
  `energy`, so a light costs no fit of its own.
- `third_party/OxidANT/shaders/common/layered_brdf.slang` — a coat over a sheen over the base (`KHR_materials_clearcoat`,
  `_sheen`, `_anisotropy`). `surface_lighting.slang`'s `material_layers()` reads a material's two rows into a
  `SurfaceLayers`, or `no_layers()` stands in. `layers_toward` fits what depends on the viewer once per shading point and
  returns the base's `energy`; then `layered_direct`, `layered_ambient` and `coat_transmission` (for what the base emits)
  take both. The fibres' lobe is `sheen.slang`'s, the stretched highlight `anisotropy.slang`'s. Without layers each is a
  branch on the material's row round the plain function. Both.
- `third_party/OxidANT/shaders/common/transmission.slang` — light that goes through a surface (`KHR_materials_transmission`, `_volume`):
  `lay_glass` reads the rows into the `SurfaceLayers`, and the lobes, the bend and the absorption follow. `lay_film` of
  `thin_film.slang` does the same for `KHR_materials_iridescence`. `glass_view.slang` finds what raster shows behind glass
  in a picture of the scene, and `glass_rays.slang` sends the ray tracer's rays on. Both.
- `Resources/ShadersSlang/common/scene_glass.slang` binds that picture for `rasterizer.slang`, and `camera_sky.slang` the sky that a traced
  camera ray ends in. This engine alone.
- `third_party/OxidANT/shaders/common/path_estimator.slang` — both path tracers' estimator: the
  Owen-scrambled Sobol sampler and its per-pixel seed (`rng_next`, `rng_next_pair`, `path_rng_seed`), Russian roulette
  (`russian_roulette_survives`) and `sample_bounce`, the one-sample MIS over
  the GGX visible-normal and cosine lobes. The C++ `path_tracing.slang`
  imports it; OxidANT's `third_party/OxidANT/shaders/tracer/traced.slang` too, and
  `third_party/OxidANT/shaders/tests/path_estimator_test.slang` emits every function to both targets.
- `third_party/OxidANT/shaders/common/shadow_pcf.slang` — the PCF kernel over a cascaded shadow map with a
  receiver-plane depth bias (`receiver_plane_depth_slope`, `pcf_visibility`). Each tap compares at the depth of the receiver's plane beneath it, the slope
  taken from the shading normal and the affine light matrix, so no derivatives
  are needed. Taps go through the `IShadowTaps` interface, whose
  implementations bounds-check in the sampling statement:
  `cascaded_shadow.slang`'s `UboCascadeMap` (the C++ forward and deferred
  paths) and OxidANT's `third_party/OxidANT/shaders/forward/forward_lighting.slang`. It filters for a sun without a size. Both.
- `third_party/OxidANT/shaders/common/soft_shadow.slang` — the filter for a sun with a size. `soft_visibility` reads the
  map 24 times for what blocks the receiver, over the cone the sun's disk opens, then compares 32 taps over a disk as
  wide as the penumbra, or as the PCF radius where that is wider (`pcf_disk_radius`). Both.
- `third_party/OxidANT/shaders/common/sun_disk.slang` — the same sun for shadow rays: a direction towards a point of its
  disk (`sun_disk_direction`), and a ray-traced pixel's 4 rays near the rim and one inside, with 11 more where those
  disagree (`sun_ray_point`, `sun_rays_agree`). `raytrace.rchit.slang` and both path tracers import it. Both.
- `third_party/OxidANT/shaders/common/thin_lens.slang` — depth of field: a camera ray from a point of the lens
  (`thin_lens_ray`). Both path tracers import it. Both.
- `third_party/OxidANT/shaders/common/punctual_light.slang` — `KHR_lights_punctual` as both renderers
  shade it. The C++ engine reads it through `Resources/ShadersSlang/common/punctual_lights.slang`,
  which owns set 0's `PUNCTUAL_LIGHTS_BINDING` (a count row, then the four
  rows per light) and `PUNCTUAL_SHADOW_MAP_BINDING` (one depth cube per shadowed light). Forward and deferred shadow the first four point and
  spot lights by their cubes and add the rest unshadowed. The closest-hit shader traces one shadow ray per light, and the path tracer samples one
  light per bounce. Both.
- `third_party/OxidANT/shaders/common/light_tiles.slang` — the punctual lights' tile lookup: a fragment's
  tile, whether it lists its lights or overflows past `MAX_LIGHTS_PER_TILE` and shades all, through each
  renderer's `ITileLightGrid`. Zero tiles shade every light. This engine bins with OxidANT's
  `render_core::tile_grid` through the bridge's `light_tiles` module, after the frame's rescale, and reads
  the grid at set 0's `TILE_LIGHT_GRID_BINDING` and `TILE_LIGHT_INDICES_BINDING` in forward and deferred.
  The traced modes loop over every light. Both.
- `third_party/OxidANT/shaders/common/punctual_shadow.slang` — both renderers' cube shadows: the row-3
  unpack, the depth formula and `punctual_shadow_visibility`, five taps
  through the `IPunctualShadowTaps` interface. This engine taps its cube
  array (`punctual_lights.slang`'s `CubeTaps`). The WebGPU renderer keeps its
  cubes as layers of one 2D depth array (slot * 6 + face) and taps them through
  the face selection and `punctual_shadow_face_coord`. A face-picked uv cannot
  leave [0,1], so neither tap needs a range check. Both.
- `third_party/OxidANT/shaders/common/cascade_visibility.slang` — the sun's cascades for both. It holds the split selection, a cascade's hit (map uv through `fullscreen_ndc_to_uv`, depth and
  whether its box holds the point), `find_cascade`'s search (the selected
  cascade, else the first coarser box that holds the point, through each
  renderer's `ICascadeSpaces`), the slope bias and `cascade_visibility`, which filters through `shadow_pcf.slang` under a
  hard sun and `soft_shadow.slang` under one with a size. `cascaded_visibility` over a renderer's `ICascadeMap` fades each cascade into the
  next across the last `CASCADE_FADE_PERCENT` of its slice. A point no box holds counts as lit. Both fit
  the cascades to the scene rect's frustum, not the whole image's. The docks are opaque, and the image's would cost every shown pixel 1.6-1.7x the texel
  size (the default docks at 1200x768), so only ground under them is retried.
- `third_party/OxidANT/shaders/common/surface_lighting.slang` and `third_party/OxidANT/shaders/common/gbuffer.slang` — the
  `SurfacePoint`, its reflectance head on and at grazing angles, how a lit point combines the shadowed sun with the
  punctual, ambient and emissive terms. It also holds the G-buffer both deferred paths write and read: rgba16f normal and metallic, whose sign -1 marks unlit.
  Rgba8 sRGB albedo and occlusion. Rgba16f roughness and emissive. Rgba8 with what the dielectric part reflects. Both.
- `third_party/OxidANT/shaders/common/cloud_upsample.slang` — the half-resolution cloud march's nearest
  half-texel depth and its depth-weighted four-texel upsample, behind
  `ICloudUpsampleTexels`, which each renderer's pass implements. Both.
- `third_party/OxidANT/shaders/common/gtao.slang` — ground-truth ambient occlusion: the horizon on each side of a slice from its
  samples' heights over the surface (`gtao_rise`, `gtao_horizon`), the light over it (`gtao_visible`), the light a
  walk outwards loses (`gtao_side` over an `IGtaoSide`, which searches where a sample leaps over an edge and lets a body
  go on behind its front), and what keeps the half-size result to a pixel's own surface (`gtao_same_surface`,
  `gtao_upsample` over an `IGtaoTexels`).
  With bent normals it also adds up the way the hidden light came from. `ssao.slang` runs it; this engine's forward and
  deferred lighting upsample through `Resources/ShadersSlang/common/screen_occlusion.slang`. Both.
- `third_party/OxidANT/shaders/common/screen_reflection.slang` — the [reflections'](post-processing.md#reflections) walk
  over the depth pyramid, how far a hit counts and which blurred level a rough surface reads. `deferred.slang`'s
  `reflections_fs_main` runs it here. Both.
- `third_party/OxidANT/shaders/common/traced_occlusion.slang` — the deferred path's
  [traced shadows and AO](traced-occlusion.md): a pixel's rays to the sun's disk and into the sky behind an
  `IOcclusionScene` (`occlusion_found`), what it joins with the last frame's (`occlusion_joined`, `occlusion_kept`) and the
  words both are packed in. The engine's rays are `Resources/ShadersSlang/raytracing/ray_query_occlusion.slang`, the WebGPU
  renderer's `third_party/OxidANT/shaders/tracer/occlusion_rays.slang`. Both.
- `third_party/OxidANT/shaders/common/specular_aa.slang` — specular anti-aliasing: the roughness that also spans the normals
  within a pixel (`roughness_over_pixel`), which the forward and geometry passes shade and store. Both.
- `third_party/OxidANT/shaders/common/contact_shadow.slang` — the shadows the maps' texels are too coarse for: a walk over
  the depth towards the sun (`contact_visibility` over an `IContactDepth`). `ssao.slang` runs it too. Both.
- `third_party/OxidANT/shaders/common/temporal.slang` — temporal anti-aliasing's resolve: the space the frames are
  averaged in (`temporal_shown`, `temporal_radiance`), a pixel's place in the last frame (`temporal_place`), what this
  frame lets the history hold (`temporal_clip`) and its weight (`temporal_frames`). `temporal_resolve` runs them over
  `taa.slang`'s `ITemporalTexels`. For the motion picture it holds how far a surface moved (`temporal_motion`) and
  whether the frame shows it (`temporal_drawn`). Both.
- `third_party/OxidANT/shaders/common/motion_picture.slang` — what each renderer's vertex stage hands to
  `motion.slang`'s fragment, and the frame's uniforms. Both.
- `third_party/OxidANT/shaders/common/fog.slang` — height fog: the air along a ray (`fog_optical_depth` and its inverse
  `fog_distance`), what the eye sees through it (`fogged` over an `IFogVolume`), and the volume that holds how much of it
  the sun reaches (`fog_column` over an `IFogSun`). `Resources/ShadersSlang/compute/fog_volume_pass.slang` fills that
  volume here and `Resources/ShadersSlang/common/scene_fog.slang` binds it for the passes that read it; the path
  integrator draws `fog_drawn_distance` instead ([Height fog](fog.md)). `through_far_air` lays a distant scene behind
  the computed sky's air. Both.
- `third_party/OxidANT/shaders/common/noise.slang` — 3D simplex noise, fractal Brownian motion and the 8x8 Bayer tile
  (`bayer_rank`), checked on both targets by OxidANT's `third_party/OxidANT/shaders/tests/noise_test.slang`. The dither
  and SSAO read the tile; no production shader imports the noise yet.
- `third_party/OxidANT/shaders/common/fullscreen.slang` — the fullscreen-triangle vertex trick
  (`vid/2*4-1`), used by every fullscreen pass on both sides. Its `uv` is the
  one per-target difference in shared code. uv (0,0) is always the target's
  top-left texel, but clip-space y = -1 is the top row in Vulkan and the bottom row in WebGPU. So `fullscreen_vs` picks the V formula with `__target_switch`
  (`spirv`: `v = (y + 1) / 2`; every other target: `v = 1 - (y + 1) / 2`). The
  WGSL emit is byte-identical to the single formula it replaced.
  `fullscreen_uv_to_ndc` is its exact inverse, switched the same way, for the
  passes that reconstruct a position from the uv (`deferred.slang` on SPIR-V, `ssao.slang` on both). `fullscreen_ndc_to_uv` is the reverse, for a
  projected point's texel (`ssao.slang`, `gpu_cull.slang`).
  `BuildIntegrity.NoShaderRedeclaresTheFullscreenUvMapping` fails on a
  hand-written copy in a `fullscreen` importer. A wrong V mirrors the frame
  about its horizontal centre line, which a vertically symmetric test scene
  cannot show; `GoldenRender.WorldUpIsScreenUp` (C++) and
  `world_up_is_screen_up` (OxidANT `third_party/OxidANT/crates/webgpu_renderer/tests/headless.rs`) pin it.
- `third_party/OxidANT/shaders/common/vertex_pose.slang` — how a pose moves a vertex. `blend_joints` blends its four
  joints' matrices, and `posed_normal` and `posed_tangent` bring its frame along. This engine's
  `Resources/ShadersSlang/compute/pose_vertices.slang` writes the posed vertices once a frame ([Animation](animation.md)); OxidANT's
  `third_party/OxidANT/shaders/forward/forward.slang` skins in its vertex stages. Both.
- `Resources/ShadersSlang/common/material_fetch.slang` — the `objectDescription` binding and the
  `fetch_object_description`/`fetch_material` lookups on it. Spirv only: the
  raster (`rasterizer.slang`, `deferred.slang`, `shadow_map.slang`),
  closest-hit/any-hit ray tracing (`raytrace.rchit.slang`,
  `raytrace.rahit.slang`, `ray_traced_bvh.slang`) and path tracing (`path_tracing.slang`) entry points.
- `Resources/ShadersSlang/common/material_rules.slang` — the binding-free glue from the fetched
  `ObjMaterial` to OxidANT's `third_party/OxidANT/shaders/common/gltf_material.slang` (below). It holds `roughness_factor` (the OBJ shininess fallback), `material_metallic_roughness`
  (glTF SS3.9.2 G=roughness/B=metallic channel swizzle), `material_masked_out`
  (alphaMode MASK, decided by `ObjMaterial::alphaMode`) and `blend_coverage`.
  Split out of `material_fetch.slang` so `path_tracing.slang` can call them, as
  with `base_color.slang` below. Spirv only, every C++ shading path (raster,
  deferred, shadow map, ray tracing, path tracing).
- `Resources/ShadersSlang/common/material_textures.slang` — the one declaration of the
  `textures[]`/`textureSamplers[]` arrays (`TEXTURES_BINDING`/`SAMPLER_BINDING`) and the readers of every material slot,
  in up to three forms. The plain ones take a fragment's derivatives. The `_over` ones take the gradients of a ray's
  `UvFootprint` (`SampleGrad`), so a traced hit reads the level and the anisotropy that raster would.
  `sample_alpha_lod0` reads the finest level for an any-hit test, which has no cone. The forms share one module: Slang
  drops the readers an entry point does not call before it checks capabilities, so a compute or ray-tracing importer
  never picks up a fragment-only one. Spirv only: `rasterizer.slang`, `deferred.slang`,
  `Resources/ShadersSlang/rasterizer/shadows/shadow_map.slang`, `Resources/ShadersSlang/common/traced_hit.slang` and
  `alpha_test.slang`; `raytrace.rchit.slang` and `path_tracing.slang` get it
  through `traced_hit.slang`, the traced modes' one hit fetch.
- `third_party/OxidANT/shaders/common/path_integrator.slang` — both renderers' path tracer. `trace_path` walks one path over an `ITracedScene`, which gives the closest hit, the
  shadow ray, the camera and bounce skies, the sun, the punctual lights and the
  furnace. `path_tracing.slang` implements it over ray queries
  or `bvh_walk` (`EnginePathScene`), OxidANT's `third_party/OxidANT/shaders/tracer/trace_shading.slang` over
  `bvh_traverse` (`TracerScene`). One closest-hit and one shadow-ray call site
  per kernel, because SwiftShader inlines a whole traversal per site. The
  clouds' depth ray takes the path loop's first pass (`PathDepth`). Both.
- `third_party/OxidANT/shaders/common/drawn_sky.slang` — the sky both renderers draw per direction. `third_party/OxidANT/shaders/sky/sky.slang`'s fragment and both path tracers' camera misses read it,
  with the disabled sky's navy (`SKYBOX_DISABLED`). `BuildIntegrity.CloudAmbientNavyIsTheDisabledSkyDisplay` holds it to
  `render_core`'s `SKY_OFF_DISPLAY`, the value the C++ navy is built from. Both.
- `third_party/OxidANT/shaders/common/sky_view.slang` — the computed sky, a clear day's after Hillaire (2020), read
  from one 64 by 96 table. `kataglyphis_render_core::atmosphere` bakes it on the CPU and `ComputedSky` uploads it. `sky_view_place` finds a direction's
  texel by its azimuth from the sun and its height over the horizon, `sky_view_radiance` blends the four about it and
  `sky_view_sun` adds the disk to what a camera sees. The sky pass, the path tracer's camera misses and
  `ibl.slang`'s `fs_sky_view_to_cube`, `AmbientMaps`'s bake of it, implement its `ISkyViewTexels`. Both.
- `third_party/OxidANT/shaders/common/sky_table.slang` — a direction drawn by the sky's light. `ISkyTable` hands out the cells
  of an alias table over a cube map, `draw_sky` picks one and `sky_table_pdf` gives the density of any direction. The path
  tracers' scenes implement it, `EnginePathScene` over the texture `SkyCells` fills. `cube_direction` and `cube_place` are a
  cube map's two mappings, which `ibl.slang`'s bake shares. Both.
- `third_party/OxidANT/shaders/common/emitters.slang` — a point drawn on the scene's glowing triangles. `IEmitters` hands out
  the alias tables' cells and a triangle's corners, `draw_emitter` picks a point and `emitter_density` says how likely one
  that a bounce met was. Both.
- `Resources/ShadersSlang/common/scene_emitters.slang` — this engine's side of it for `EnginePathScene`: the buffers
  `SceneEmitters` fills, the place a hit belongs to (`emitter_place_of`), and a drawn point shaded as a ray would find it
  (`scene_emitter_surface`). Spirv only.
- `third_party/OxidANT/shaders/common/photo_sky.slang` — `turn_about_up`, the photo sky's turn about up. It
  puts the photo's sun under the light's azimuth. `sky.slang` turns by `mode.y`, the path tracer's camera
  miss by the `skybox_yaw` push constant, and `ambient.slang` and the path tracer's bounce misses turn what they
  read from the baked maps by `iblParams.z`.
  `SkyBox::skyYaw` takes the yaw from OxidANT's `render_core::photo_sun`, which finds the photo's sun once
  per load. Both.
- `third_party/OxidANT/shaders/common/bvh_walk.slang` — the walk over the two-level hierarchy that `kataglyphis_assets::bvh`
  builds. `walk_bvh` finds the closest hit or any hit in an `IBvhScene`, which says where the nodes and triangles lie and
  whether a triangle's alpha lets the ray through. OxidANT's `bvh_traverse.slang` implements it over WebGPU's storage
  buffers, `bvh_rays.slang` over this engine's. Both.
- `Resources/ShadersSlang/common/ray_traversal.slang` — what the traced shaders ask of a scene's rays: `IRayTraversal`'s
  `meets`, for the closest hit or the first one found, and the `RayHit` it returns. Shading code calls the interface, so it is written once for
  both `ray_queries.slang` and `bvh_rays.slang`. Spirv only.
- `third_party/OxidANT/shaders/common/blend_chance.slang` — which BLEND surfaces a ray meets: `blend_choice` draws a
  path ray's choice, `passes_blend` applies one to a triangle, and `behind_blend` is where a ray goes on
  ([Path Tracing](path-tracing.md#glass)). Both.
- `third_party/OxidANT/shaders/common/ray_cone.slang` — how wide a traced ray is: `camera_cone` from the next pixel's ray,
  `bounced_cone` past a surface, and `cone_footprint`, the ellipse it cuts from a triangle in UV. Both renderers; its
  vectors come from OxidANT's `shader_vectors_ray_cone.py`.
- `Resources/ShadersSlang/common/ray_queries.slang` — `IRayTraversal` over the device's acceleration structures.
  Its alpha test is `alpha_test.slang`'s `commit_unmasked_candidates`. Spirv only.
- `Resources/ShadersSlang/common/bvh_rays.slang` — `IRayTraversal` over `bvh_walk`, for a device without ray tracing
  ([Path Tracing](path-tracing.md#without-ray-tracing-hardware)). Spirv only.
- `Resources/ShadersSlang/common/traced_hit.slang` — this engine's ray-traced hit. `traced_surface` fetches a hit triangle's
  vertices and material, its textures as wide as the ray's cone, for `raytrace.rchit.slang`, `ray_traced_bvh.slang` and `path_tracing.slang`. `SceneShadows`
  tells the integrator's `light_left` whether a shadow ray met nothing, a solid surface or glass. Spirv only; `BuildIntegrity.TracedModesShareOneHitFetchAndOneIntegrator` keeps the callers on it.
- `Resources/ShadersSlang/common/cascaded_shadow.slang` — this engine's map binding and
  `calc_cascaded_shadow` over OxidANT's `cascade_visibility.slang`. Spirv only:
  the raster and deferred lighting paths (`rasterizer.slang`, `deferred.slang`).
- `Resources/ShadersSlang/common/base_color.slang` — `base_color` (glTF base colour =
  `baseColorFactor * sampled texture`) and the per-slot UV accessors over
  `gltf_material.slang`'s `transform_uv` (KHR_texture_transform), in a
  bindingless module so every spirv shading path can import it. It keeps `Resources/ShadersSlang/rasterizer/rasterizer.slang`,
  `Resources/ShadersSlang/deferred/deferred.slang`, `Resources/ShadersSlang/raytracing/raytrace.rchit.slang` and
  `Resources/ShadersSlang/path_tracing/path_tracing.slang` in agreement with the reference
  `prim.base_color * baseSample` in `third_party/OxidANT/shaders/forward/forward.slang` (wgsl, not an
  importer). Before it, those four dropped `baseColorFactor` whenever a
  material also had a texture. The alpha half travels separately:
  the glTF loader puts `baseColorFactor[0..2]` in `diffuse` and
  `baseColorFactor[3]` in `dissolve`, which `material_masked_out()` multiplies
  into the sampled alpha (the `ObjMaterial` table in
  [`model-loading.md`](model-loading.md)). Spirv only.
- `Resources/ShadersSlang/common/emission.slang` — the glTF emissive rule (`material_emission`:
  `emissiveFactor` \* sampled `emissiveTexture`, or the factor alone without a
  texture). Spirv only, all four raster/RT shading paths (`rasterizer.slang`,
  `deferred.slang`, `raytrace.rchit.slang`, `path_tracing.slang`).
- OxidANT's `third_party/OxidANT/shaders/common/gltf_material.slang` (both targets) — the material rules
  both renderers sample with, once. They are `transform_uv` (KHR_texture_transform),
  `tangent_space_normal` (the texel to tangent space, z rebuilt from xy for a
  two-channel BC5 map) and `apply_normal_map` (glTF SS3.9.3; on a doubleSided
  back face it negates the mapped normal as a whole, which reverses tangent,
  bitangent and normal together, SS3.9.2), `mirror_sign` and
  `normal_transform` (the cofactor the raster vertex stages take the normal
  transform from, so the push constants carry only the model matrix),
  `material_metallic` (held in [0, 1]), `material_roughness` (floored) and
  `alpha_masked_out` (an explicit alpha mode plus cutoff,
  `third_party/OxidANT/shaders/common/alpha_mode.slang`'s `ALPHA_OPAQUE`/`ALPHA_MASK`/`ALPHA_BLEND`, which
  `ObjMaterial.hpp` includes). Its vector kernel checks every function on both
  targets. The C++ shading paths reach it through `material_rules.slang`,
  `material_textures.slang`, `base_color.slang` and `raster_geometry.slang`.
  The Rust renderer's `forward.slang` and tracer call it directly.
- `third_party/OxidANT/shaders/common/hdr_safe.slang` (OxidANT's) — `hdr_safe`, the clamp
  every write to an RGBA16F HDR target ends in. It takes radiance to `[0, HDR_MAX]` with
  `HDR_MAX = 65000`, under fp16's 65504, and NaN to 0, found by its bits
  because WGSL may assume floats are finite. Here: the forward and deferred
  outputs and the deferred G-buffer's emission, the ray-generation store, and
  the path tracer's per-sample sum and output store. In OxidANT the forward
  pass, the sky, bloom and the tracer. Both.
- `Resources/ShadersSlang/common/alpha_test.slang` — `alpha_lets_through`, whether a ray passes a glTF MASK or BLEND
  triangle. It runs in `raytrace.rahit.slang`'s any-hit shader, in
  `commit_unmasked_candidates`, the ray-query candidate loop that `ray_queries.slang` and `ray_query_occlusion.slang`
  run for want of an any-hit stage, and in `bvh_rays.slang`. Spirv only.
- `third_party/OxidANT/shaders/common/volumetric_clouds.slang` — the volumetric clouds. It holds the noise volume's texel (`noise_volume_texel`), `cloud_unpack` of the SceneUBO's four
  cloud `vec4`s, the axis-aligned box test, density, the light's optical
  depth (`light_optical_depth`), the sun's multiple-scattering octaves, the sky ambient (`CloudAmbient`) and `march_clouds`. The march stops at the scene
  depth (`cloud_scene_distance`) and steps a long path more often. Every
  caller passes the ambient its host averaged from the sky it draws (C++:
  `Resources/ShadersSlang/compute/clouds.slang`, from the `SceneUBO`'s
  `cloudAmbientTop`/`cloudAmbientBottom`). The noise comes in through the `ICloudNoise`
  interface, which Slang specializes per caller: the C++ `Resources/ShadersSlang/compute/clouds.slang`
  passes its combined `Sampler3D`, OxidANT's `third_party/OxidANT/shaders/clouds/cloud_march.slang` a
  texture plus a sampler. Both. [`clouds.md`](clouds.md) owns the behaviour.
- `third_party/OxidANT/shaders/common/cloud_shadow.slang` — the clouds' shadow on the sun and
  the sky: the sun-space map's frame, its bake of the box's optical depth, the bilinear lookup lit passes
  take through `ICloudShadowTexels`, and the sky's share along a ray or over a surface's hemisphere. Both. Here `Resources/ShadersSlang/compute/cloud_shadow_pass.slang`
  bakes it and the spirv-only `Resources/ShadersSlang/common/cloud_shadow_map.slang` reads it for every lit pass.
- `third_party/OxidANT/shaders/common/sky_model.slang` — the analytic sky's horizon/zenith/ground gradient
  (`sky_gradient`), sun disk (`sun_disk`) and diffuse hemisphere irradiance
  approximation (`hemisphere_irradiance`). They are shared by `third_party/OxidANT/shaders/sky/sky.slang` (both
  renderers' background), `third_party/OxidANT/shaders/common/ambient.slang` (the analytic ambient, whose
  reflections and irradiance must agree with the background) and the WebGPU
  tracer's miss shading (`third_party/OxidANT/shaders/tracer/trace_shading.slang`). The C++
  engine never draws `sky.slang`'s procedural mode: without faces its cube map
  holds the same gradient, baked by `Src/GraphicsEngineVulkan/scene/sky_box/AnalyticSky.hpp`, which copies
  the three colours `BuildIntegrity.AnalyticSkyMatchesOxidantsSkyModel` pins.
  There is deliberately no combined `sky_radiance`: each caller takes its
  light direction and intensity from its own uniform block or, in
  `analytic_ambient`, as arguments, over `sky_gradient` + `sun_disk`. `third_party/OxidANT/crates/webgpu_renderer/tests/sky_constants.rs`
  pins the three gradient constants a third time on the Rust CPU side
  (`render::ibl::SKY_ZENITH`/`SKY_HORIZON`/`SKY_GROUND`, consumed by
  `EnvironmentImage::sky`'s panorama).
