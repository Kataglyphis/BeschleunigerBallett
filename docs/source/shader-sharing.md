# Sharing Shader Code Between the C++ Vulkan Engine and the Rust WebGPU Renderer

**[Slang](https://shader-slang.com/) is the single source of truth.** One
`.slang` source compiles to SPIR-V (Vulkan/C++) and WGSL (WebGPU/Rust),
including shared entry points where the two renderers' passes coincide.

## The pipeline (current)

[`shader-build-pipeline.md`](shader-build-pipeline.md) owns the build wiring,
compile commands, output directories, staleness rules and fast iteration. On
the Rust side its combined WGSL emit replaces the crates' hand-written WGSL;
their `include_str!` calls are unchanged and now read Slang-emitted text,
`histogram.wgsl` included.

Ownership: OxidANT's `shaders/` owns all WebGPU Slang entry points and the
shared modules under `shaders/common/`; the last table on this page lists them. This repo
consumes them through `third_party/OxidANT/shaders`; Vulkan entry points and
Vulkan-specific material modules stay in `Resources/ShadersSlang/`. OxidANT
can compile and check its generated WGSL without a superproject checkout.

## Why Slang (not GLSL, not naga/WGSL-as-source)

WGSL used to be the shared-math source, translated by `naga` into GLSL the C++
engine `#include`d (retired; the history is in git). That shared *functions* but not
*entry points*: the generated SPIR-V/GLSL carried WebGPU binding decorations
that do not match the Vulkan engine's descriptor layout.

Slang's parameter binding (`[vk::binding(i,s)]` → `@binding(i) @group(s)` in
WGSL) aligns the two binding models, so entry points are shareable too. Slang
also targets SPIR-V directly, ray tracing pipeline and ray query included.
WebGPU/WGSL has neither, so those shaders are Slang only for language unity on
the C++ side and emit one target.

### Target status (verified against slangc in VulkanSDK 1.4.350.0)

| Target | Status | Notes |
| --- | --- | --- |
| SPIR-V (Vulkan) | stable | Rasterization, compute, ray tracing pipeline, ray query, descriptor sets, push constants |
| WGSL (WebGPU) | experimental | Functional (official `wgpu-html5` example uses it). No ray tracing, ray query, mesh/tessellation/geometry shaders, wave intrinsics, `f64`, `i8`/`u8` |

WGSL fallback policy: a shared shader that Slang cannot express for the
WGSL target at all (not merely emit) gets hand-written WGSL and no Slang
source, rather than a Slang source nothing on the C++ side consumes that would
still have to be kept in sync. No shader needs it today: the last one,
`histogram.wgsl`, is Slang since its workgroup atomics became `Atomic<uint>`
([`shader-build-pipeline.md`](shader-build-pipeline.md)).

## Architecture: Slang-native, not `#include`

Slang is module- and entry-point-centric: a no-entry-point math module cannot
be emitted to GLSL/WGSL text, and imported functions are name-mangled in the
emit, so sharing goes through Slang's module system, not textual `#include`:

- Shared math lives under `third_party/OxidANT/shaders/common/`. All of
  its modules are imported on both targets. The C++-only modules sit under
  `Resources/ShadersSlang/common/`, shared across the raster, deferred,
  shadow-map, ray tracing and path tracing paths. The shared-module-targets
  table below is the exact, gated mapping.
- Entry points `import` the math modules and compile to the target(s)
  their renderer needs. Slang links modules internally, so mangling is a
  non-issue.
- Where the passes genuinely differ (they composite differently), each
  renderer keeps its own entry points over the same imported math.
- Target-local modules sit beside their entry points, not under `common/`.
  `third_party/OxidANT/shaders/forward/forward_lighting.slang` is the WebGPU forward and G-buffer lighting.
  `third_party/OxidANT/shaders/forward/frame_sun.slang` is the frame, cascades and clouds it shares with the fog's
  volume. The compute tracers have `third_party/OxidANT/shaders/tracer/bvh_traverse.slang` and
  `third_party/OxidANT/shaders/tracer/trace_shading.slang`. They compile to WGSL only.
  `Resources/ShadersSlang/raytracing/ray_traced.slang` is the light of this engine's ray-traced mode, for the closest-hit
  shader and the compute pass, SPIR-V only. Slang finds them in the importer's own directory, and the reachable-function
  gate follows those imports as it does `common/`.

## What is wired today

The shared math modules, imported by entry points and never emitted directly, each have a line on
[Shared shader modules](shader-modules.md).

These entry-point sources serve both renderers.
`third_party/OxidANT/shaders/sky/sky.slang` is the sky each draws into its HDR target: the C++ engine
compiles its `vs_vulkan_main` (`SV_VulkanVertexID`, since `SV_VertexID` needs
draw parameters a Raspberry Pi 5's v3dv lacks) and `fs_main` to SPIR-V through
OxidANT's manifest rows, which build them in its CI too, and fills
`SkyUniforms` from `Src/GraphicsEngineVulkan/scene/sky_box/SkyUniforms.hpp`; the combined
`sky.wgsl` carries the extra entry unused. `third_party/OxidANT/shaders/fxaa/fxaa.slang` is FXAA after the
tonemap: the C++ engine compiles only its `fs_main`, behind `post.slang`'s
`SV_VulkanVertexID` vertex, and fills `FxaaUniforms` from
`Src/GraphicsEngineVulkan/renderer/FxaaUniforms.hpp` (z 0: post's intermediate holds sRGB-encoded
bytes). `third_party/OxidANT/shaders/histogram/histogram.slang` is auto exposure: the C++ engine dispatches its three kernels as they are,
over the same two-float exposure buffer `post.slang` reads. `third_party/OxidANT/shaders/bloom/bloom.slang` is bloom, whose three fragment
entries the C++ engine compiles behind `post.slang`'s vertex, as `third_party/OxidANT/shaders/ssao/ssao.slang`'s occlusion and blur
and `third_party/OxidANT/shaders/taa/taa.slang`'s four resolves.
Two read the scene alone and two read it under its clouds. One of each pair reads MSAA samples.
`third_party/OxidANT/shaders/particles/` holds the particles: the C++ engine dispatches the three kernels of `simulate.slang` as
they are and draws `sprites.slang` from its `vs_vulkan_main` ([Particles](particles.md)).
The four pyramid steps of `third_party/OxidANT/shaders/reflection_levels/reflection_levels.slang` run behind it too.
`third_party/OxidANT/shaders/depth_resolve/depth_resolve.slang`'s fragment runs behind the same vertex while the forward
path multisamples; its SPIR-V row is this repository's.
`third_party/OxidANT/shaders/motion/motion.slang`'s fragment shades the motion picture behind
`Resources/ShadersSlang/motion/moved_mesh.slang`'s vertices, which the C++ engine has posed already
([`post-processing.md`](post-processing.md)). Every other source compiles to one target. `third_party/OxidANT/shaders/tonemap/tonemap.slang` (WGSL) and `Resources/ShadersSlang/post/post.slang` (SPIR-V) look
like one pass but are separate sources: the C++ side's `Resources/ShadersSlang/post/post.slang`
also composites clouds via push constants, so it never merged with the Rust
tonemap shader.

<!-- shader-targets:begin -->
| File | Target |
| --- | --- |
| `third_party/OxidANT/shaders/bloom/bloom.slang` | both |
| `third_party/OxidANT/shaders/clouds/cloud_march.slang` | wgsl |
| `third_party/OxidANT/shaders/clouds/cloud_noise.slang` | wgsl |
| `Resources/ShadersSlang/compute/cloud_shadow_pass.slang` | spirv |
| `Resources/ShadersSlang/compute/clouds.slang` | spirv |
| `Resources/ShadersSlang/compute/fog_volume_pass.slang` | spirv |
| `Resources/ShadersSlang/compute/noise_volume.slang` | spirv |
| `Resources/ShadersSlang/compute/pose_vertices.slang` | spirv |
| `Resources/ShadersSlang/culling/hi_z_build.slang` | spirv |
| `Resources/ShadersSlang/culling/occlusion_cull.slang` | spirv |
| `third_party/OxidANT/shaders/debug_lines/debug_lines.slang` | both |
| `Resources/ShadersSlang/deferred/deferred.slang` | spirv |
| `Resources/ShadersSlang/deferred/deferred_draw_textures.slang` | spirv |
| `Resources/ShadersSlang/deferred/deferred_uniform_index.slang` | spirv |
| `third_party/OxidANT/shaders/depth_resolve/depth_resolve.slang` | both |
| `third_party/OxidANT/shaders/draw_cull/draw_cull.slang` | wgsl |
| `third_party/OxidANT/shaders/forward/fog_volume.slang` | wgsl |
| `third_party/OxidANT/shaders/forward/forward.slang` | wgsl |
| `third_party/OxidANT/shaders/fxaa/fxaa.slang` | both |
| `third_party/OxidANT/shaders/gpu_cull/gpu_cull.slang` | wgsl |
| `third_party/OxidANT/shaders/hdr_present/hdr_present.slang` | both |
| `third_party/OxidANT/shaders/histogram/histogram.slang` | both |
| `third_party/OxidANT/shaders/ibl/ibl.slang` | both |
| `third_party/OxidANT/shaders/motion/motion.slang` | both |
| `Resources/ShadersSlang/motion/moved_mesh.slang` | spirv |
| `third_party/OxidANT/shaders/occlusion_bbox/occlusion_bbox.slang` | wgsl |
| `third_party/OxidANT/shaders/outline/outline.slang` | wgsl |
| `third_party/OxidANT/shaders/particles/simulate.slang` | both |
| `third_party/OxidANT/shaders/particles/sprites.slang` | both |
| `Resources/ShadersSlang/path_tracing/denoise_show.slang` | spirv |
| `Resources/ShadersSlang/path_tracing/path_tracing.slang` | spirv |
| `Resources/ShadersSlang/path_tracing/path_tracing_bvh.slang` | spirv |
| `Resources/ShadersSlang/post/post.slang` | spirv |
| `Resources/ShadersSlang/rasterizer/rasterizer.slang` | spirv |
| `Resources/ShadersSlang/rasterizer/rasterizer_draw_textures.slang` | spirv |
| `Resources/ShadersSlang/rasterizer/rasterizer_uniform_index.slang` | spirv |
| `Resources/ShadersSlang/rasterizer/shadows/shadow_map.slang` | spirv |
| `Resources/ShadersSlang/rasterizer/shadows/shadow_map_draw_textures.slang` | spirv |
| `Resources/ShadersSlang/rasterizer/shadows/shadow_map_uniform_index.slang` | spirv |
| `Resources/ShadersSlang/raytracing/ray_query_occlusion.slang` | spirv |
| `Resources/ShadersSlang/raytracing/ray_traced_bvh.slang` | spirv |
| `Resources/ShadersSlang/raytracing/raytrace.rahit.slang` | spirv |
| `Resources/ShadersSlang/raytracing/raytrace.rchit.slang` | spirv |
| `Resources/ShadersSlang/raytracing/raytrace.rgen.slang` | spirv |
| `Resources/ShadersSlang/raytracing/raytrace.rmiss.slang` | spirv |
| `Resources/ShadersSlang/raytracing/shadow.rmiss.slang` | spirv |
| `third_party/OxidANT/shaders/reflection_levels/reflection_levels.slang` | both |
| `third_party/OxidANT/shaders/scene_behind/scene_behind.slang` | both |
| `third_party/OxidANT/shaders/sky/sky.slang` | both |
| `third_party/OxidANT/shaders/ssao/ssao.slang` | both |
| `third_party/OxidANT/shaders/taa/taa.slang` | both |
| `third_party/OxidANT/shaders/tex_quad/tex_quad.slang` | wgsl |
| `third_party/OxidANT/shaders/tonemap/tonemap.slang` | wgsl |
| `third_party/OxidANT/shaders/tracer/denoise_passes.slang` | both |
| `third_party/OxidANT/shaders/tracer/occlusion_passes.slang` | both |
| `third_party/OxidANT/shaders/tracer/occlusion_rays.slang` | wgsl |
| `third_party/OxidANT/shaders/tracer/trace_debug.slang` | wgsl |
| `third_party/OxidANT/shaders/tracer/trace_resolve.slang` | wgsl |
| `third_party/OxidANT/shaders/tracer/traced.slang` | wgsl |
<!-- shader-targets:end -->

CI guards: OxidANT's vector kernels, `tests/<module>_test.slang`, run every public
function of their `common/` module once per case of
`tests/vectors/<module>.json` (inputs, f64 references, a tolerance per output;
OxidANT's `third_party/OxidANT/docs/shaders.md` § Vector kernels). Both targets are checked on a
device. OxidANT's `shader_vectors.rs` dispatches the WGSL.
`Integration.SharedSlangKernelsMeetTheirVectors`
(`Test/commit/VulkanEngine/sharedShaderVectorsSuite.cpp`) dispatches the SPIR-V
of this engine's build. A miss names its module, case and component. The test
loops over every vector file, so the next kernel needs no edit here. The table above
excludes them (see its gating test). OxidANT's
`third_party/OxidANT/shaders/tests/volumetric_clouds_test.slang` and `third_party/OxidANT/shaders/tests/shadow_pcf_test.slang` are the
reverse guards: SPIR-V only, they import `volumetric_clouds` with a
`Sampler3D` and `shadow_pcf` with a `Sampler2DArrayShadow` the way the C++
engine does, so OxidANT's own CI proves both still emit for this engine;
`third_party/OxidANT/shaders/tests/constants_test.slang` does the same for `constants` and
`trace_constants`. `BuildIntegrity.NoShaderCopiesASharedLeafModule` fails a
file in either tree that keeps a private copy of a leaf module's constant,
literal or function (OxidANT's `third_party/OxidANT/scripts/check-shared-shader-copies.py` holds
its own tree to the same rules).

The local cloud-volume shader is `Resources/ShadersSlang/compute/noise_volume.slang` so Slang's
`import noise;` resolves OxidANT's `third_party/OxidANT/shaders/common/noise.slang`. A local file named
`noise.slang` shadowed that shared module in the compiler's include order;
the dual-target test then failed with `E30015 undefined identifier` on
`snoise` and `fbm` before it could test the shared math.
`BuildIntegrity.NoVulkanShaderShadowsASharedModule` now fails on any local
`.slang` named like a file in OxidANT's `shaders/`, which is why this repo's
`third_party/OxidANT/shaders/common/hdr_safe.slang` went in the pin bump that brought OxidANT's.

Shared-module targets: the per-`common/`-module counterpart of the table
above, computed the same way (an import-graph walk over `shader-manifest.json`)
and gated by the same kind of test. `tests/*.slang` count as real consumers,
so a module that only its vector kernel imports still shows both targets.
`(unused)` would mark a module under `common/` that nothing imports.

<!-- shared-module-targets:begin -->
| Module | Target |
| --- | --- |
| `third_party/OxidANT/shaders/common/aces.slang` | both |
| `third_party/OxidANT/shaders/common/alpha_mode.slang` | both |
| `Resources/ShadersSlang/common/alpha_test.slang` | spirv |
| `third_party/OxidANT/shaders/common/ambient.slang` | both |
| `Resources/ShadersSlang/common/ambient_maps.slang` | spirv |
| `third_party/OxidANT/shaders/common/anisotropy.slang` | both |
| `Resources/ShadersSlang/common/base_color.slang` | spirv |
| `third_party/OxidANT/shaders/common/blend_chance.slang` | both |
| `third_party/OxidANT/shaders/common/bloom_filter.slang` | both |
| `third_party/OxidANT/shaders/common/box_cull.slang` | both |
| `third_party/OxidANT/shaders/common/brdf.slang` | both |
| `third_party/OxidANT/shaders/common/brdf_energy_fit.slang` | both |
| `Resources/ShadersSlang/common/bvh_rays.slang` | spirv |
| `third_party/OxidANT/shaders/common/bvh_walk.slang` | both |
| `third_party/OxidANT/shaders/common/camera_ray.slang` | both |
| `third_party/OxidANT/shaders/common/cascade_visibility.slang` | both |
| `Resources/ShadersSlang/common/camera_sky.slang` | spirv |
| `Resources/ShadersSlang/common/cascaded_shadow.slang` | spirv |
| `third_party/OxidANT/shaders/common/cloud_shadow.slang` | both |
| `Resources/ShadersSlang/common/cloud_shadow_map.slang` | spirv |
| `third_party/OxidANT/shaders/common/cloud_upsample.slang` | both |
| `third_party/OxidANT/shaders/common/color_lut.slang` | both |
| `third_party/OxidANT/shaders/common/constants.slang` | both |
| `third_party/OxidANT/shaders/common/contact_shadow.slang` | both |
| `Resources/ShadersSlang/common/culled_draw.slang` | spirv |
| `third_party/OxidANT/shaders/common/debug_view.slang` | both |
| `third_party/OxidANT/shaders/common/denoise.slang` | both |
| `third_party/OxidANT/shaders/common/drawn_sky.slang` | both |
| `Resources/ShadersSlang/common/emission.slang` | spirv |
| `third_party/OxidANT/shaders/common/emitters.slang` | both |
| `third_party/OxidANT/shaders/common/exposure.slang` | both |
| `third_party/OxidANT/shaders/common/fog.slang` | both |
| `third_party/OxidANT/shaders/common/fullscreen.slang` | both |
| `third_party/OxidANT/shaders/common/gbuffer.slang` | both |
| `third_party/OxidANT/shaders/common/glass_rays.slang` | both |
| `third_party/OxidANT/shaders/common/glass_view.slang` | both |
| `third_party/OxidANT/shaders/common/gltf_material.slang` | both |
| `third_party/OxidANT/shaders/common/gtao.slang` | both |
| `third_party/OxidANT/shaders/common/hdr_display.slang` | both |
| `third_party/OxidANT/shaders/common/hdr_safe.slang` | both |
| `third_party/OxidANT/shaders/common/layered_bounce.slang` | both |
| `third_party/OxidANT/shaders/common/layered_brdf.slang` | both |
| `third_party/OxidANT/shaders/common/light_tiles.slang` | both |
| `third_party/OxidANT/shaders/common/limits.slang` | both |
| `Resources/ShadersSlang/common/material_fetch.slang` | spirv |
| `Resources/ShadersSlang/common/material_rules.slang` | spirv |
| `Resources/ShadersSlang/common/material_textures.slang` | spirv |
| `Resources/ShadersSlang/common/mesh_instances.slang` | spirv |
| `third_party/OxidANT/shaders/common/motion_picture.slang` | both |
| `third_party/OxidANT/shaders/common/noise.slang` | both |
| `third_party/OxidANT/shaders/common/particles.slang` | both |
| `third_party/OxidANT/shaders/common/path_estimator.slang` | both |
| `third_party/OxidANT/shaders/common/path_integrator.slang` | both |
| `third_party/OxidANT/shaders/common/photo_sky.slang` | both |
| `third_party/OxidANT/shaders/common/punctual_light.slang` | both |
| `Resources/ShadersSlang/common/punctual_lights.slang` | spirv |
| `third_party/OxidANT/shaders/common/punctual_shadow.slang` | both |
| `Resources/ShadersSlang/common/push_constants.slang` | spirv |
| `Resources/ShadersSlang/common/raster_geometry.slang` | spirv |
| `third_party/OxidANT/shaders/common/ray_cone.slang` | both |
| `Resources/ShadersSlang/common/ray_queries.slang` | spirv |
| `Resources/ShadersSlang/common/ray_traversal.slang` | spirv |
| `Resources/ShadersSlang/common/scene_debug.slang` | spirv |
| `third_party/OxidANT/shaders/common/scene_depth.slang` | both |
| `Resources/ShadersSlang/common/scene_emitters.slang` | spirv |
| `Resources/ShadersSlang/common/scene_fog.slang` | spirv |
| `Resources/ShadersSlang/common/scene_glass.slang` | spirv |
| `Resources/ShadersSlang/common/scene_types.slang` | spirv |
| `Resources/ShadersSlang/common/screen_occlusion.slang` | spirv |
| `third_party/OxidANT/shaders/common/screen_reflection.slang` | both |
| `third_party/OxidANT/shaders/common/shadow_pcf.slang` | both |
| `Resources/ShadersSlang/common/shared_constants.slang` | spirv |
| `third_party/OxidANT/shaders/common/sheen.slang` | both |
| `third_party/OxidANT/shaders/common/skin_stream.slang` | both |
| `third_party/OxidANT/shaders/common/sky_model.slang` | both |
| `third_party/OxidANT/shaders/common/sky_table.slang` | both |
| `third_party/OxidANT/shaders/common/sky_view.slang` | both |
| `third_party/OxidANT/shaders/common/sky_visibility.slang` | both |
| `third_party/OxidANT/shaders/common/soft_shadow.slang` | both |
| `third_party/OxidANT/shaders/common/specular_aa.slang` | both |
| `third_party/OxidANT/shaders/common/sun_disk.slang` | both |
| `third_party/OxidANT/shaders/common/sun_mask.slang` | both |
| `third_party/OxidANT/shaders/common/surface_lighting.slang` | both |
| `third_party/OxidANT/shaders/common/temporal.slang` | both |
| `third_party/OxidANT/shaders/common/thin_film.slang` | both |
| `third_party/OxidANT/shaders/common/thin_lens.slang` | both |
| `third_party/OxidANT/shaders/common/tonemappers.slang` | both |
| `third_party/OxidANT/shaders/common/trace_constants.slang` | both |
| `Resources/ShadersSlang/common/traced_hit.slang` | spirv |
| `third_party/OxidANT/shaders/common/traced_occlusion.slang` | both |
| `third_party/OxidANT/shaders/common/transmission.slang` | both |
| `Resources/ShadersSlang/common/uv1_slots.slang` | spirv |
| `third_party/OxidANT/shaders/common/vertex_pose.slang` | both |
| `third_party/OxidANT/shaders/common/volumetric_clouds.slang` | both |
<!-- shared-module-targets:end -->

Status: all C++ shaders are on Slang SPIR-V (all 8 loading sites), and all
Rust shaders on Slang-emitted WGSL, every WebGPU pass written target-neutral
(OxidANT's `third_party/OxidANT/docs/shaders.md`); a pass gains its SPIR-V row with the C++ change
that binds it.

## Known glTF loader divergences (not shader-shared, but the two renderers must stay honest about it)

Both renderers parse glTF with OxidANT's loader. The C++ column is what its cxx
bridge flattens (`third_party/OxidANT/crates/assets/src/flat.rs`) and `GltfLoaderRust.cpp` copies into `ObjMaterial`
and `Vertex`.

| Feature | C++ `GltfLoader` | Rust `gltf_loader` | Note |
| --- | --- | --- | --- |
| UV sets beyond TEXCOORD_0 | `uv_set_mask`'s five bits become `ObjMaterial::uv1SlotMask`; `TEXCOORD_1` lands in `Vertex::texture_coords1` (a copy of TEXCOORD_0 when absent) | `uv_set_bit` reads each slot's `texCoord`, which `KHR_texture_transform`'s `texCoord` overrides, into `uv_set_mask`; TEXCOORD_2+ warns and samples TEXCOORD_0; `tangent_uv_set` follows the normal texture | Parity for the five slots both read, the shadow passes included (C++'s `shadow_map.slang` takes TEXCOORD_1 at location 5). |
| `KHR_materials_unlit` | the flat material's `unlit` becomes `ObjMaterial::unlit`, honoured in all four shading paths (`rasterizer.slang`, `deferred.slang`, `raytrace.rchit.slang`, `path_tracing.slang`) | reads `material.unlit()` into `CpuMaterial::unlit` | Parity: both loaders and every shading path on both sides treat the extension identically. |
| `occlusionTexture` + `occlusionStrength` | the flat material carries it as a linear slot with its strength and transform (`ObjMaterial::occlusionTextureID`, `occlusionStrength`, `occlusion_uv_transform_row0`/`_row1`, uv1 bit 4); `resolved_occlusion()` scales the ambient term only, in forward, in deferred (through the G-buffer's albedo alpha) and in `raytrace.rchit.slang` | reads `occlusion_texture()`/`occlusion_strength` into `CpuMaterial::occlusion_texture`/`occlusion_strength` | Parity: both take `gltf_material.slang`'s `material_occlusion()` and scale `ambient.slang`'s `sky_ambient()` by it; neither path tracer reads it, as both gather their indirect light. |
| `KHR_materials_clearcoat`, `_sheen`, `_anisotropy` | the flat material's rows become `ObjMaterial::lobes` and `sheen`; `traced_hit.slang` and `rasterizer.slang` make them `surface_lighting.slang`'s `SurfaceLayers`. Deferred lights such a mesh as a plain one, then draws it again with forward's shader where it is in front | reads the three extensions into `CpuMaterial::layers`; deferred draws it again too | Parity: `layered_brdf.slang` shades them in all modes of both renderers. Neither reads the extensions' textures. |
| `KHR_materials_transmission`, `_volume`, `_iridescence` | the flat material's rows become `ObjMaterial::glass`, `absorption` and `film`. Raster draws glass after the sky over a picture of what lies behind it (`SceneBehindStage`), the traced modes send the ray on, and a light's ray too, for a coloured shadow | reads the three extensions into `CpuMaterial::layers`; `SceneBehindPass` takes the same picture | Parity: `transmission.slang`, `thin_film.slang`, `glass_view.slang`, `glass_rays.slang` and `light_left` of `path_integrator.slang` hold the rules of both renderers. Raster casts a whole shadow in both. Neither reads the extensions' textures. |
| Per-slot `KHR_texture_transform` | the flat material gives every slot its own transform (`uv_transform_row0`/`_row1`, `normal_uv_transform_row0`/`_row1`, `metallic_roughness_uv_transform_row0`/`_row1`, `emissive_uv_transform_row0`/`_row1`, `occlusion_uv_transform_row0`/`_row1`) | the same five slots | Parity. |
| `alphaMode` `BLEND` | the flat model sets `ObjMaterial::alphaMode` to `ALPHA_BLEND` and `MeshRange::alphaBlended`; forward and deferred skip the mesh, then draw it last, farthest first by its bounds centre's distance to the eye, src-alpha blended with depth test on and writes off (deferred shades it forward after the lighting pass); a traced ray passes it by `blend_chance.slang` ([Path Tracing](path-tracing.md#glass)) | `AlphaMode::Blend` drives the same sorted pass (the `alpha_blend` primitive flag and its distance sort), forward and deferred; the tracer passes it by the same module | Parity in all modes. Neither renderer sorts within a mesh, so raster composites a self-overlapping BLEND mesh in index order, and the tracers by distance. |
| Roughness default when `Pr` is unauthored (OBJ path) | OxidANT's one OBJ reader (`kataglyphis_assets::obj`, `material.rs`) sets `ObjMaterial::roughness` from `Ns` through `roughness_factor()`'s `sqrt(2/(Ns+2))` curve, clamped `[0.045, 1.0]`; without `Pr` and `Ns` it is 1 (owner, 2026-11-19) | the same reader, through the glTF it writes | Parity: one rule for both renderers. |
| `map_d` (OBJ per-texel opacity map) | the reader's flat model hands `map_d` over as its own linear slot, `ObjMaterial::alphaTextureID`, a `MASK` cut-out at `alphaCutoff = 0.5`, honoured in `rasterizer.slang`, `deferred.slang`, `shadow_map.slang` and `Resources/ShadersSlang/common/alpha_test.slang` | the in-memory GLB the native app opens an OBJ through (`obj::obj_to_glb`, `apply_masks`) composites the mask's red channel into the base colour's alpha and emits `alphaMode: MASK` at the same 0.5 cutoff | Parity in what is cut; C++ samples the mask at its own resolution, Rust resizes it to the base colour's. |

## Which C++ shading path reads which `ObjMaterial` field

A new `ObjMaterial` field is not done when *one* shading path reads it:
`BuildIntegrity.EveryObjMaterialFieldIsReadByAShader` only asks whether *some*
`.slang` source mentions `material.<field>`, so a field read by
`rasterizer.slang` and silently dropped by `path_tracing.slang` still passes.
This table is the per-path answer: one row per `ObjMaterial` member
(`Resources/ShadersSlang/common/scene_types.slang`), one column per C++ shading path
(`deferred.slang`'s is `geometry_fs_main`, `raytrace.rchit.slang`'s
`rchit_main`, `path_tracing.slang`'s `path_tracing_main`); the two alpha-only
consumers `shadow_map.slang`/`alpha_test.slang` share a column, since neither
shades a colour. A cell names the expression or helper that reads the field on
that path, or says "not read" and why. The asymmetries it pins, so they stop
being rediscovered one field at a time:

- `metallic` and `roughness` are a full factor-or-texture read on all four paths.
- `shininess` is only reachable through `roughness_factor()`'s
  negative-`roughness` fallback ("(fallback)" in its row).
- `dissolve` is read only inside `material_masked_out()` and `blend_coverage()`. A
  traced path has no alpha test of its own: that runs earlier, in `alpha_test.slang`'s
  `alpha_lets_through()`. Only `raytrace.rchit.slang` reads it again, to lay
  one BLEND surface over the next.

| Member | `rasterizer.slang` | `deferred.slang` | `raytrace.rchit.slang` | `path_tracing.slang` | `shadow_map.slang` / `alpha_test.slang` |
| --- | --- | --- | --- | --- | --- |
| `diffuse` | `material.diffuse` (untextured) / `base_color()` (textured) | `material.diffuse` (untextured) / `base_color()` (textured) | `material.diffuse` (untextured) / `base_color()` (textured) | `material.diffuse` (untextured) / `base_color()` (textured) | not read — alpha testing only discards a fragment, never shades a colour |
| `emission` | `resolved_emission()` | `resolved_emission()` | `resolved_emission_over()` | `resolved_emission_over()` (skipped in furnace-test mode) | not read — no lighting |
| `shininess` | `resolved_metallic_roughness()` (fallback) | `resolved_metallic_roughness()` (fallback) | `resolved_metallic_roughness_over()` (fallback) | `resolved_metallic_roughness_over()` (fallback) | not read — no lighting |
| `dissolve` | `material_masked_out()` | `material_masked_out()` | `blend_coverage()`; the MASK cut-out runs in the any-hit shader (`raytrace.rahit.slang`, via `alpha_test.slang`) | not read — candidates are alpha-tested earlier, by `alpha_test.slang`'s `alpha_lets_through()` | `material_masked_out()` / `blend_coverage()` |
| `textureID` | `material.textureID` | `material.textureID` | `material.textureID` | `material.textureID` | `material.textureID` |
| `alphaCutoff` | `material_masked_out()` | `material_masked_out()` | not read — see `dissolve` | not read — see `dissolve` | `material_masked_out()` |
| `uv_transform_row0` | `sample_base_color()` | `sample_base_color()` | `base_color_uv()` | `base_color_uv()` | `sample_base_color()` |
| `uv_transform_row1` | `sample_base_color()` | `sample_base_color()` | `base_color_uv()` | `base_color_uv()` | `sample_base_color()` |
| `metallic` | `resolved_metallic_roughness()` | `resolved_metallic_roughness()` | `resolved_metallic_roughness_over()` | `resolved_metallic_roughness_over()` | not read — no lighting |
| `roughness` | `resolved_metallic_roughness()` | `resolved_metallic_roughness()` | `resolved_metallic_roughness_over()` | `resolved_metallic_roughness_over()` | not read — no lighting |
| `emissiveTextureID` | `resolved_emission()` | `resolved_emission()` | `resolved_emission_over()` | `resolved_emission_over()` | not read — no lighting |
| `normalTextureID` | `resolved_normal()` | `resolved_normal()` | `material.normalTextureID` (outer guard) / `resolved_normal_over()` | `material.normalTextureID` (outer guard) / `resolved_normal_over()` | not read — no normal mapping |
| `normalScale` | `resolved_normal()` | `resolved_normal()` | `resolved_normal_over()` | `resolved_normal_over()` | not read — no normal mapping |
| `metallicRoughnessTextureID` | `resolved_metallic_roughness()` | `resolved_metallic_roughness()` | `resolved_metallic_roughness_over()` | `resolved_metallic_roughness_over()` | not read — no lighting |
| `normal_uv_transform_row0` | `resolved_normal()` | `resolved_normal()` | `resolved_normal_over()` | `resolved_normal_over()` | not read — no normal mapping |
| `normal_uv_transform_row1` | `resolved_normal()` | `resolved_normal()` | `resolved_normal_over()` | `resolved_normal_over()` | not read — no normal mapping |
| `metallic_roughness_uv_transform_row0` | `resolved_metallic_roughness()` | `resolved_metallic_roughness()` | `resolved_metallic_roughness_over()` | `resolved_metallic_roughness_over()` | not read — no lighting |
| `metallic_roughness_uv_transform_row1` | `resolved_metallic_roughness()` | `resolved_metallic_roughness()` | `resolved_metallic_roughness_over()` | `resolved_metallic_roughness_over()` | not read — no lighting |
| `emissive_uv_transform_row0` | `resolved_emission()` | `resolved_emission()` | `resolved_emission_over()` | `resolved_emission_over()` | not read — no lighting |
| `emissive_uv_transform_row1` | `resolved_emission()` | `resolved_emission()` | `resolved_emission_over()` | `resolved_emission_over()` | not read — no lighting |
| `unlit` | `material.unlit` | `material.unlit` | `material.unlit` | `material.unlit` | not read — MASK alpha testing runs regardless of `unlit` |
| `alphaTextureID` | `material.alphaTextureID` | `material.alphaTextureID` | not read — see `dissolve` | not read — see `dissolve` | `material.alphaTextureID` |
| `uv1SlotMask` | `base_color_uv()` / the per-slot accessors, through `slot_uv()` | `base_color_uv()` / the per-slot accessors, through `slot_uv()` | `base_color_uv()` / the `_over` accessors, through `slot_uv()` | `base_color_uv()` / the `_over` accessors, through `slot_uv()` | `base_color_uv()` |
| `alphaMode` | `material_masked_out()` / `blend_coverage()` (the output alpha the transparent pass blends by) | `material_masked_out()`; a BLEND mesh skips the G-buffer and is shaded by `rasterizer.slang` after the lighting pass | `blend_coverage()`, how much the surface covers of the next one | not read — see `dissolve`; a path meets a BLEND surface by chance and then shades it whole | `material.alphaMode` (outer guard) / `material_masked_out()` / `blend_coverage()` |
| `occlusionTextureID` | `resolved_occlusion()` | `resolved_occlusion()` into the G-buffer's albedo alpha | `resolved_occlusion_over()` | not read — the path tracer gathers its own indirect light | not read — no lighting |
| `occlusionStrength` | `resolved_occlusion()` | `resolved_occlusion()` | `resolved_occlusion_over()` | not read — see `occlusionTextureID` | not read — no lighting |
| `occlusion_uv_transform_row0` | `resolved_occlusion()` | `resolved_occlusion()` | `resolved_occlusion_over()` | not read — see `occlusionTextureID` | not read — no lighting |
| `occlusion_uv_transform_row1` | `resolved_occlusion()` | `resolved_occlusion()` | `resolved_occlusion_over()` | not read — see `occlusionTextureID` | not read — no lighting |
| `dielectric` | `material.dielectric` | `material.dielectric`, over the G-buffer's fourth target | `material.dielectric` | `material.dielectric` | not read — no lighting |
| `lobes` | `material_layers()` | not read — the G-buffer is full, so `rasterizer.slang` draws a mesh with layers again after the lighting pass | `material_layers()` | `material_layers()` | not read — no lighting |
| `sheen` | `material_layers()` | not read — see `lobes` | `material_layers()` | `material_layers()` | not read — no lighting |
| `glass` | `lay_glass()` | not read — see `lobes`; `rasterizer.slang` draws glass after the sky | `lay_glass()` | `lay_glass()` | not read — glass casts a whole shadow |
| `absorption` | `lay_glass()` | not read — see `glass` | `lay_glass()` | `lay_glass()` | not read — see `glass` |
| `film` | `lay_film()` | not read — see `lobes` | `lay_film()` | `lay_film()` | not read — no lighting |

## Beyond shaders

Shared assets and a side-by-side comparison harness are Phase G of OxidANT's
`third_party/OxidANT/crates/webgpu_renderer/docs/webgpu-renderer-roadmap.md`.
