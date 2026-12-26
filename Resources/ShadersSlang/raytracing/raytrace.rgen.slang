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
    RayTracedHit closest_lit(CameraRay camera, float from)
    {
        HitPayload payload;
        payload.hit_value = float3(0);
        payload.is_hit = 0.0;
        payload.hit_t = 0.0;
        payload.coverage = 0.0;

        RayDesc ray;
        ray.Origin = camera.origin;
        ray.Direction = camera.direction;
        ray.TMin = from;
        ray.TMax = camera.length;

        // Not RAY_FLAG_FORCE_OPAQUE: that would skip raytrace.rahit.slang's alpha test for primary rays.
        TraceRay(TLAS,
            RAY_FLAG_NONE,
            0xFFu,      // cull mask
            0u,         // sbt record offset
            0u,         // record stride
            0u,         // miss index
            ray,
            payload);
        RayTracedHit lit = { payload.hit_value, payload.coverage, payload.hit_t, payload.is_hit > 0.5 };
        return lit;
    }
};

[shader("raygeneration")]
void rgen_main()
{
    // From the near plane through the pixel centre to the far plane, where raster clips.
    CameraRay camera = camera_ray_through_pixel(clip_to_world(globalUBO), float2(DispatchRaysIndex().xy) + 0.5,
        float2(DispatchRaysDimensions().xy));
    PipelineCameraRays rays;
    RayTracedPixel pixel = ray_traced_pixel(globalUBO, sceneUBO, camera, rays);
    image[DispatchRaysIndex().xy] = pixel.color;
    tracedDepth[DispatchRaysIndex().xy] = pixel.depth;
}
