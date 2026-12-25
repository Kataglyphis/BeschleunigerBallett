import camera_ray;
import scene_types;
import rt_types;
import path_integrator;
import ray_traced;
import ray_traversal;
import traced_hit;

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[vk::binding(TLAS_BINDING, 1)] RaytracingAccelerationStructure TLAS;

// The pipeline's own shadow rays. The shadow miss clears the payload.
struct PipelineShadowRays : IShadowRays
{
    bool any_hit(TracedSegment segment)
    {
        RayDesc shadowRay;
        shadowRay.Origin = segment.origin;
        shadowRay.Direction = segment.direction;
        shadowRay.TMin = segment.tmin;
        shadowRay.TMax = segment.tmax;
        bool shadowed = true;
        TraceRay(TLAS,
            RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER,
            0xFFu,
            0u, 0u, 1u,   // sbt offset, stride, miss index (shadow miss)
            shadowRay,
            shadowed);
        return shadowed;
    }
};

[shader("closesthit")]
void rchit_main(
    inout HitPayload payload,
    in BuiltInTriangleIntersectionAttributes attribs)
{
    // InstanceID() is the model's first-mesh index (ASManager::createTLAS); GeometryIndex() the mesh within it.
    RayHit hit;
    hit.object = InstanceID() + GeometryIndex();
    hit.place = InstanceIndex();
    hit.primitive = PrimitiveIndex();
    hit.barycentrics = attribs.barycentrics;
    hit.distance = RayTCurrent();
    hit.object_to_world = ObjectToWorld3x4();
    hit.world_to_object = WorldToObject3x4();
    hit.front_face = HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE;
    float2 middle = float2(DispatchRaysIndex().xy) + 0.5;
    float2 size = float2(DispatchRaysDimensions().xy);
    // rgen's ray, whose length the hit has overwritten.
    CameraRay camera = camera_ray_through_pixel(clip_to_world(globalUBO), middle, size);
    TracedSurface s = traced_surface(hit, WorldRayDirection(), ray_traced_cone(globalUBO, sceneUBO, camera, middle, size));

    // The clouds' depth needs every primary hit's distance, an unlit one's too.
    payload.hit_t = hit.distance;
    payload.is_hit = 1.0;
    payload.coverage = s.coverage;
    PipelineShadowRays rays;
    payload.hit_value = ray_traced_light(rays, sceneUBO, s, WorldRayDirection(), DispatchRaysIndex().xy);
}
