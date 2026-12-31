import camera_ray;
import scene_types;
import ray_traced;
import rt_types;

[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[vk::binding(TLAS_BINDING, 1)] RaytracingAccelerationStructure TLAS;
[vk::binding(OUT_IMAGE_BINDING, 1)] RWTexture2D<float4> image;
[vk::binding(TRACED_DEPTH_IMAGE_BINDING, 1)] RWTexture2D<float> tracedDepth;

[[vk::push_constant]] PushConstantRaytracing pc_ray;

// The pipeline's camera rays, whose surfaces the closest-hit stage lights.
struct PipelineCameraRays : ICameraRays
{
    RayTracedHit closest_lit(CameraLeg leg)
    {
        HitPayload payload = {};
        payload.cone = float2(leg.cone.width, leg.cone.spread);
        payload.turn = leg.turn;
        payload.onward_absorption = leg.medium;
        payload.flags = leg.wants_light ? CAMERA_WANTS_LIGHT : 0u;

        RayDesc ray;
        ray.Origin = leg.origin;
        ray.Direction = leg.direction;
        ray.TMin = leg.from;
        ray.TMax = leg.reach;

        // Not RAY_FLAG_FORCE_OPAQUE: that would skip raytrace.rahit.slang's alpha test for primary rays.
        TraceRay(TLAS,
            RAY_FLAG_NONE,
            0xFFu,      // cull mask
            0u,         // sbt record offset
            0u,         // record stride
            0u,         // miss index
            ray,
            payload);
        RayTracedHit met = {};
        met.found = payload.is_hit > 0.5;
        met.light = payload.hit_value;
        met.coverage = payload.coverage;
        met.distance = payload.hit_t;
        met.lit = (payload.flags & CAMERA_LIT) != 0u;
        met.glass = (payload.flags & CAMERA_GLASS) != 0u;
        met.frosted = (payload.flags & CAMERA_FROSTED) != 0u;
        met.way.origin = payload.onward_origin;
        met.way.direction = payload.onward_direction;
        met.way.left = payload.onward_left;
        met.way.crossed = (payload.flags & CAMERA_CROSSED) != 0u;
        met.way.absorption = payload.onward_absorption;
        return met;
    }
};

[shader("raygeneration")]
void rgen_main()
{
    // From the near plane through the pixel centre to the far plane, where raster clips.
    float2 middle = float2(DispatchRaysIndex().xy) + 0.5;
    float2 size = float2(DispatchRaysDimensions().xy);
    CameraRay camera = camera_ray_through_pixel(clip_to_world(globalUBO), middle, size);
    RayTracedView view = { globalUBO, pc_ray.sky_mode, pc_ray.skybox_yaw, DispatchRaysIndex().xy,
        ray_traced_cone(globalUBO, sceneUBO, camera, middle, size) };
    PipelineCameraRays rays;
    RayTracedPixel pixel = ray_traced_pixel(view, sceneUBO, camera, rays);
    image[DispatchRaysIndex().xy] = pixel.color;
    tracedDepth[DispatchRaysIndex().xy] = pixel.depth;
}
