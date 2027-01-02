// Limits and binding slots both compilers read: C++ includes this file, so only `static const int NAME = N;` lines.

// The cascade count and PCF radius both renderers share are OxidANT's limits.slang.

// The texture arrays where the device lets no slot stay unwritten; others have more (textureSlotsFor).
static const int MAX_TEXTURE_COUNT = 128;

// Main render descriptor set (rasterizer and raytracer).
static const int globalUBO_BINDING = 0;
static const int sceneUBO_BINDING = 1;
static const int OBJECT_DESCRIPTION_BINDING = 2;
static const int TEXTURES_BINDING = 3;
static const int SAMPLER_BINDING = 4;
static const int SHADOW_MAP_BINDING = 5;
// KHR_lights_punctual lights: a count row, then four rows per light (punctual_light.slang's layout).
static const int PUNCTUAL_LIGHTS_BINDING = 6;
// Point and spot light shadows: a cube-array depth map, one cube per shadowed light.
static const int PUNCTUAL_SHADOW_MAP_BINDING = 7;
// The skybox's baked environment (AmbientMaps): irradiance and prefiltered cubes, then the split sum's table.
static const int IBL_IRRADIANCE_BINDING = 8;
static const int IBL_PREFILTERED_BINDING = 9;
static const int IBL_BRDF_LUT_BINDING = 10;
// SSAO's half-size occlusion (SsaoStage), which the raster paths' ambient light takes.
static const int SSAO_BINDING = 11;
// The tile-light grid the raster lighting reads: each tile's [count, offset], then the light indices behind them.
static const int TILE_LIGHT_GRID_BINDING = 12;
static const int TILE_LIGHT_INDICES_BINDING = 13;
// The clouds' optical depth towards the sun (OxidANT's cloud_shadow.slang), which every lit pass reads.
static const int CLOUD_SHADOW_BINDING = 14;
// The share of the sun's light that reaches the fog (OxidANT's fog.slang), which every pass that draws the scene reads.
static const int FOG_VOLUME_BINDING = 15;
// How much sky each place in the scene sees, or a texel while SceneUBO::skyVisibility holds no grid.
static const int SKY_VISIBILITY_BINDING = 16;
// Beside SSAO's occlusion, the way the light it hides came from (SsaoStage), or no way while bent normals are off.
static const int HIDDEN_WAY_BINDING = 17;
// The picture behind the glass with its depth, level by level (SceneBehindStage), or a texel while no glass shows.
static const int SCENE_BEHIND_BINDING = 18;

// One draw's own material textures, for a device that cannot index TEXTURES_BINDING; the shadow passes hold set 1.
static const int DRAW_TEXTURE_SET = 2;
static const int DRAW_BASE_COLOR_BINDING = 0;
static const int DRAW_ALPHA_BINDING = 1;
static const int DRAW_NORMAL_BINDING = 2;
static const int DRAW_METALLIC_ROUGHNESS_BINDING = 3;
static const int DRAW_EMISSIVE_BINDING = 4;
static const int DRAW_OCCLUSION_BINDING = 5;
static const int DRAW_TEXTURE_COUNT = 6;

// Ray-tracing set (ray- and path-traced shaders only).
static const int TLAS_BINDING = 0;
static const int OUT_IMAGE_BINDING = 1;
// Path-tracing history: one per renderer, not per swapchain image, as it persists across frames.
static const int ACCUMULATION_IMAGE_BINDING = 2;
// Primary-hit NDC depth of a ray- or path-traced frame, which the clouds read in place of a raster depth buffer.
static const int TRACED_DEPTH_IMAGE_BINDING = 3;
// The skybox's cube map, which a path-traced bounce that misses samples as the sky it draws.
static const int SKYBOX_CUBEMAP_BINDING = 4;
// The computed sky's table (OxidANT's sky_view.slang), which a camera ray that misses reads while that sky shows.
static const int SKY_VIEW_BINDING = 5;
// What the path tracer keeps for its denoiser (OxidANT's denoise.slang); a few unused bytes while nothing is denoised.
static const int DENOISE_TRACED_BINDING = 6;
// Where the device has no ray tracing, the top level of the BVH a compute pass walks (OxidANT's bvh_walk.slang).
static const int TRACE_NODES_BINDING = 7;
static const int TRACE_INSTANCES_BINDING = 8;
// The cells the path tracer draws the sky by (OxidANT's sky_table.slang), black until a sky with a bright part shows.
static const int SKY_CELLS_BINDING = 9;
// The glowing meshes where they stand, each object's first of those, and their triangles (scene_emitters.slang).
static const int EMITTER_PLACES_BINDING = 10;
static const int EMITTER_OBJECTS_BINDING = 11;
static const int EMITTER_CELLS_BINDING = 12;

// G-buffer textures (set 1), sampled by the deferred lighting pass.
static const int GBUFFER_NORMAL_BINDING = 0;
static const int GBUFFER_ALBEDO_BINDING = 1;
static const int GBUFFER_MATERIAL_BINDING = 2;
static const int GBUFFER_DEPTH_BINDING = 3;
static const int GBUFFER_DIELECTRIC_BINDING = 4;
// The shares of the sun and the sky that rays found open (OxidANT's traced_occlusion.slang), or a few unused bytes.
static const int GBUFFER_OCCLUSION_BINDING = 5;

// The reflections' own set; their bindings lie past a draw's textures, whose set number other passes give the same.
static const int REFLECTION_SET = 2;
static const int NEAREST_DEPTHS_BINDING = 6;
static const int LIT_LEVELS_BINDING = 7;
