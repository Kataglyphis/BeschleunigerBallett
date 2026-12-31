import scene_types;
import blend_chance;
import bvh_rays;
import camera_ray;
import path_integrator;
import ray_traced;
import ray_traversal;
import traced_hit;

// The ray-traced mode in one compute pass, for a device without a ray-tracing pipeline: raytrace.*.slang's picture.

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

struct PushConstantRaytracingBvh
{
    uint width;
    uint height;
    // The dispatch's tile of the frame, in pixels.
    uint tile_x;
    uint tile_y;
    uint tile_width;
    uint tile_height;
    // PushConstantRaytracing's.
    float sky_mode;
    float skybox_yaw;
};

[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[vk::binding(OUT_IMAGE_BINDING, 1)] RWTexture2D<float4> image;
[vk::binding(TRACED_DEPTH_IMAGE_BINDING, 1)] RWTexture2D<float> tracedDepth;

[[vk::push_constant]] PushConstantRaytracingBvh pc_ray;

// The pass's camera rays, whose surfaces it lights in place.
struct ComputeCameraRays : ICameraRays
{
    uint2 at;

    RayTracedHit closest_lit(CameraLeg leg)
    {
        TracedSegment segment = { leg.origin, leg.from, leg.direction, leg.reach, leg.cone, MEETS_SEEN_BLENDS };
        BvhRays rays;
        RayHit hit;
        if (!rays.meets(segment, false, hit))
            return {};
        SceneShadows<BvhRays> shadows;
        return lit_hit(shadows, sceneUBO, traced_surface(hit, leg.direction, leg.cone), leg, hit.distance, at);
    }
};

[shader("compute")]
[numthreads(8, 8, 1)]
void ray_traced_bvh_main(uint3 tid : SV_DispatchThreadID)
{
    // One tile of the frame per dispatch (PathTracingDispatch.hpp's plan), so none outlasts a GPU watchdog.
    if (tid.x >= pc_ray.tile_width || tid.y >= pc_ray.tile_height)
        return;
    uint2 at = uint2(pc_ray.tile_x, pc_ray.tile_y) + tid.xy;

    // From the near plane through the pixel centre to the far plane, where raster clips.
    float2 middle = float2(at) + 0.5;
    float2 size = float2(uint2(pc_ray.width, pc_ray.height));
    CameraRay camera = camera_ray_through_pixel(clip_to_world(globalUBO), middle, size);
    RayTracedView view = { globalUBO, pc_ray.sky_mode, pc_ray.skybox_yaw, at,
        ray_traced_cone(globalUBO, sceneUBO, camera, middle, size) };
    ComputeCameraRays rays = { at };
    RayTracedPixel pixel = ray_traced_pixel(view, sceneUBO, camera, rays);
    image[at] = pixel.color;
    tracedDepth[at] = pixel.depth;
}
