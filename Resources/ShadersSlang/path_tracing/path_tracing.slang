import scene_types;
import ambient;
import ambient_maps;
import blend_chance;
import camera_ray;
import cloud_shadow_map;
import denoise;
import drawn_sky;
import emitters;
import fog;
import fullscreen;
import hdr_safe;
import path_estimator;
import path_integrator;
import photo_sky;
import punctual_light;
import punctual_lights;
import ray_cone;
import scene_depth;
import scene_emitters;
import sky_model;
import sky_view;
import thin_lens;
import ray_traversal;
import trace_constants;
import traced_hit;
#ifdef KATAGLYPHIS_COMPUTE_BVH
import bvh_rays;
typealias SceneRays = BvhRays;
#else
import ray_queries;
typealias SceneRays = RayQueries;
#endif

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

// The engine's path tracer over OxidANT's path_integrator.slang, SPIR-V only. See docs/source/path-tracing.md.

struct PushConstantPathTracing
{
    float4 clearColor;
    uint width;
    uint height;
    // The dispatch's tile of the frame, in pixels.
    uint tile_x;
    uint tile_y;
    uint tile_width;
    uint tile_height;
    // The first of this dispatch's samples among the frame's, the samples it adds, and the samples a pixel held before.
    uint first_sample;
    uint samples;
    uint accumulated;
    uint max_bounces;
    // Furnace mode's white surface: its metallic and roughness, for the dielectric and the metal furnace alike.
    float furnace_metallic;
    float furnace_roughness;
    // Nonzero when the clouds or the debug lines read this frame's traced depth.
    uint keeps_depth;
    // drawn_sky's mode: a camera ray that misses sees the cube map, the disabled sky's navy or the computed sky.
    float sky_mode;
    // The photo sky's yaw about up: a camera miss turns its cube map lookup by it.
    float skybox_yaw;
    // The brightest a sample may be, hdr_safe.slang's clamp_sample; 0 turns the firefly clamp off.
    float clamp_sample;
    // Depth of field, thin_lens.slang's: a radius of 0 is a pinhole.
    float lens_radius;
    float focus_distance;
    // 0 without the denoiser, else 1 + the samples of the views before: a kept view's numbers go on from theirs.
    uint denoise;
    // sky_table.slang's cells a side of a cube face; 0 leaves the sky to the bounces.
    uint sky_table_edge;
    // The places of glowing meshes that emitters.slang draws from; 0 leaves their light to the bounces.
    uint emitter_places;
};

[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[vk::binding(OUT_IMAGE_BINDING, 1)] RWTexture2D<float4> image;
[vk::binding(ACCUMULATION_IMAGE_BINDING, 1)] RWTexture2D<float4> accumulationImage;
[vk::binding(TRACED_DEPTH_IMAGE_BINDING, 1)] RWTexture2D<float> tracedDepth;
[vk::binding(SKYBOX_CUBEMAP_BINDING, 1)] SamplerCube skyboxCubemap;
[vk::binding(SKY_VIEW_BINDING, 1)] Texture2D<float4> skyView;
[vk::binding(SKY_CELLS_BINDING, 1)] Texture2D<float4> skyCells;
// The mean with the depth, then denoise.slang's guide in two pictures behind it.
[vk::binding(DENOISE_TRACED_BINDING, 1)] RWStructuredBuffer<float4> denoiseTraced;

[[vk::push_constant]] PushConstantPathTracing pc_ray;

struct SkyViewTexture : ISkyViewTexels
{
    float3 texel(int2 at)
    {
        return skyView.Load(int3(at, 0)).rgb;
    }
};

// The engine's scene for path_integrator.slang: the device's rays, the drawn sky, the IBL, the raster's lights.
struct EnginePathScene : ITracedScene
{
    SceneRays rays;

    bool closest(TracedSegment segment, out TracedSurface s)
    {
        RayHit hit;
        bool found = rays.closest_hit(segment, hit);
        s = found ? traced_surface(hit, segment.direction, segment.cone) : no_surface();
        if (found && pc_ray.emitter_places > 0u && any(s.emissive > 0.0))
        {
            uint place = emitter_place_of(hit);
            s.emitter_density = place < pc_ray.emitter_places ? emitter_density(this, place, hit.primitive) : 0.0;
        }
        return found;
    }
    bool visible(TracedSurface s, float3 l, float distance, uint blends)
    {
        float3 origin = s.position + s.face_normal * TRACE_SURFACE_OFFSET;
        return !rays.any_hit(shadow_segment(origin, l, min(distance, TRACE_TMAX), blends));
    }
    float3 camera_sky(float3 dir)
    {
        // Never the procedural sky, so drawn_sky gets no light for it: without faces the cube map holds AnalyticSky.hpp's bake.
        float3 towards = normalize(dir);
        float3 image;
        if (sky_is_computed(pc_ray.sky_mode))
        {
            SkyViewTexture texels;
            image = computed_sky(texels, towards, sun_direction(), sun_radiance(), sun_tan_radius());
        }
        else
            image = skyboxCubemap.SampleLevel(turn_about_up(towards, pc_ray.skybox_yaw), 0.0).rgb;
        return drawn_sky(pc_ray.sky_mode, image, dir, float3(0.0, 1.0, 0.0), 0.0);
    }
    float3 bounce_sky(float3 origin, float3 dir)
    {
        // The Sun's Ambient slider scales it, as the raster's ambient term; the baked IBL while the skybox shows.
        float3 baked = iblPrefiltered.SampleLevel(turn_about_up(dir, sceneUBO.iblParams.z), 0.0).rgb
                       + sceneUBO.skyGround.rgb * share_below_horizon(dir.y, 0.0);
        float3 sky = sceneUBO.iblParams.x > 0.5 ? baked : sky_gradient(dir);
        sky *= scene_cloud_sky(sceneUBO, origin, dir);
        return sky * sceneUBO.dirLight.direction.w;
    }
    float3 sun_direction()
    {
        return normalize(-sceneUBO.dirLight.direction.xyz);
    }
    float sun_tan_radius()
    {
        return sceneUBO.sunDisk.x;
    }
    float3 sun_radiance()
    {
        return sceneUBO.dirLight.color.rgb * sceneUBO.dirLight.color.w;
    }
    float sun_transmittance(float3 position)
    {
        return scene_cloud_transmittance(sceneUBO, position);
    }
    Fog fog()
    {
        return fog_unpack(sceneUBO.fog);
    }
    uint punctual_count()
    {
        return punctual_light_count();
    }
    PunctualLight punctual(uint index)
    {
        return fetch_punctual_light(index);
    }
    // Furnace mode (KATAGLYPHIS_PT_FURNACE): one white surface everywhere and a uniform sky of clearColor.rgb.
    bool furnace_on()
    {
        return pc_ray.clearColor.w > 0.5;
    }
    float3 furnace_sky()
    {
        return pc_ray.clearColor.rgb;
    }
    float2 furnace_material()
    {
        return float2(pc_ray.furnace_metallic, pc_ray.furnace_roughness);
    }
    // The cells SkyCells.hpp keeps, turned as the maps bounce_sky() reads.
    uint sky_table_edge()
    {
        return pc_ray.sky_table_edge;
    }
    float4 sky_table_cell(uint index)
    {
        uint edge = pc_ray.sky_table_edge;
        return skyCells.Load(int3(int(index % edge), int(index / edge), 0));
    }
    float sky_table_yaw()
    {
        return sceneUBO.iblParams.z;
    }
    TracedSurface emitter_surface(TracedSegment segment, EmitterPoint drawn)
    {
        return scene_emitter_surface(segment, drawn);
    }
    uint emitter_instances()
    {
        return pc_ray.emitter_places;
    }
    EmitterCell emitter_instance(uint index)
    {
        return emitterPlaces[index].cell;
    }
    EmitterCell emitter_triangle(uint index)
    {
        return emitterCells[index];
    }
    EmitterCorners emitter_corners(uint instance, uint triangle)
    {
        return scene_emitter_corners(instance, triangle);
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void path_tracing_main(uint3 tid : SV_DispatchThreadID)
{
    // One tile of the frame per dispatch (PathTracingDispatch.hpp's plan), so none outlasts a GPU watchdog.
    if (tid.x >= pc_ray.tile_width || tid.y >= pc_ray.tile_height)
        return;
    uint2 pixel = uint2(pc_ray.tile_x, pc_ray.tile_y) + tid.xy;
    uint2 resolution = uint2(pc_ray.width, pc_ray.height);
    uint pixelIndex = resolution.x * pixel.y + pixel.x;

    float4x4 clipToWorld = clip_to_world(globalUBO);
    EnginePathScene scene;

    // The clouds' and the denoiser's depth: the unjittered centre ray, through the frame's first sample's pass.
    bool denoises = pc_ray.denoise != 0u && pc_ray.samples > 0u;
    bool depthWanted = (pc_ray.keeps_depth != 0u || denoises) && pc_ray.first_sample == 0u;
    CameraRay centre = camera_ray_through_pixel(clipToWorld, float2(pixel) + 0.5, float2(resolution));
    PathDepth probe = no_depth();
    probe.wanted = depthWanted;
    probe.ray.origin = centre.origin;
    probe.ray.tmin = 0.0;
    probe.ray.direction = centre.direction;
    probe.ray.tmax = centre.length;
    probe.ray.cone = camera_cone(centre,
        camera_ray_through_pixel(clipToWorld, float2(pixel) + float2(0.5, 1.5), float2(resolution)), PATH_PIXEL_SHARE);
    if (denoises && !depthWanted)
    {
        // A frame's later dispatches take the pixel's middle from what its first one found.
        float2 ndc = fullscreen_uv_to_ndc((float2(pixel) + 0.5) / float2(resolution));
        DenoiseSurface middle = denoise_surface(clipToWorld, ndc, denoiseTraced[pixelIndex].a, float3(0.0));
        probe.hit = middle.hit;
        probe.position = middle.position;
    }

    float3 summedColor = float3(0.0);
    DenoiseGuide seen = denoise_no_guide();
    uint stream = max(pc_ray.denoise, 1u) - 1u + pc_ray.accumulated;
    // A done picture adds no sample, but its depth may still be read: one probe path, whose light is dropped.
    uint paths = max(pc_ray.samples, depthWanted ? 1u : 0u);
    for (uint sampleIdx = 0u; sampleIdx < paths; sampleIdx++)
    {
        // The sample's index in the mean picks its numbers, so tiles and chunks never change what a pixel draws.
        PathRng rngState = path_rng_seed(pixelIndex, stream + sampleIdx);
        // Jitter within the pixel so accumulation anti-aliases edges instead of only denoising.
        float2 pixelCenter = float2(pixel) + rng_next_pair(rngState);
        // The camera segment runs from the near plane to the far plane, as raster sees; later ones leave a surface.
        CameraRay camera = camera_ray_through_pixel(clipToWorld, pixelCenter, float2(resolution));
        // Its textures' width is the pinhole's, a part of the pixel that the samples share.
        RayCone cone = camera_cone(camera,
            camera_ray_through_pixel(clipToWorld, pixelCenter + float2(0.0, 1.0), float2(resolution)), PATH_PIXEL_SHARE);
        // A pinhole draws no numbers for its lens, so its picture is the one without this branch.
        if (pc_ray.lens_radius > 0.0)
            camera = thin_lens_ray(clipToWorld, camera, pc_ray.lens_radius, pc_ray.focus_distance, rng_next_pair(rngState));
        TracedSegment segment;
        segment.origin = camera.origin;
        segment.tmin = 0.0;
        segment.direction = camera.direction;
        segment.tmax = camera.length;
        segment.cone = cone;
        // trace_path draws each ray's own choice.
        segment.blends = MEETS_MOST_BLENDS;
        // One NaN or Inf sample would poison the running mean until the next reset.
        float3 radiance = clamp_sample(hdr_safe(trace_path(scene, segment, pc_ray.max_bounces, rngState, probe)),
            pc_ray.clamp_sample);
        if (sampleIdx < pc_ray.samples)
        {
            summedColor += radiance;
            seen = denoise_added(seen, radiance, probe.albedo, probe.normal);
        }
        probe.wanted = false;
    }

    // The far plane's on a miss, like a cleared depth buffer.
    float depth = FAR_DEPTH;
    if (probe.hit)
    {
        float4 clip = mul(globalUBO.projection, mul(globalUBO.view, float4(probe.position, 1.0)));
        depth = clip.z / clip.w;
    }
    if (depthWanted && pc_ray.keeps_depth != 0u)
        tracedDepth[pixel] = depth;

    // The running mean weighs every sample alike, however the frames and their dispatches split them.
    float before = float(pc_ray.accumulated);
    float3 previous = pc_ray.accumulated > 0u ? accumulationImage[pixel].rgb : float3(0.0);
    float3 mean = previous;
    if (pc_ray.samples > 0u)
    {
        mean = (previous * before + summedColor) / (before + float(pc_ray.samples));
        accumulationImage[pixel] = float4(mean, 1.0);
    }
    image[pixel] = float4(hdr_safe(mean), 1.0);
    if (!denoises)
        return;
    uint pixels = resolution.x * resolution.y;
    denoiseTraced[pixelIndex] = float4(mean, depthWanted ? depth : denoiseTraced[pixelIndex].a);
    DenoiseGuide guide = { denoiseTraced[pixelIndex + pixels], denoiseTraced[pixelIndex + 2u * pixels] };
    guide = denoise_averaged(guide, before, seen, float(pc_ray.samples));
    denoiseTraced[pixelIndex + pixels] = guide.albedo;
    denoiseTraced[pixelIndex + 2u * pixels] = guide.normal;
}
