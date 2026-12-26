import scene_types;
import rt_types;
import path_integrator;
import ray_traced;
import ray_traversal;
import traced_hit;

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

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
    CameraLeg leg;
    leg.origin = WorldRayOrigin();
    leg.from = RayTMin();
    leg.direction = WorldRayDirection();
    leg.reach = RayTCurrent();
    leg.cone.width = payload.cone.x;
    leg.cone.spread = payload.cone.y;
    leg.turn = payload.turn;
    leg.wants_light = (payload.flags & CAMERA_WANTS_LIGHT) != 0u;
    TracedSurface s = traced_surface(hit, leg.direction, leg.cone);
    PipelineShadowRays rays;
    RayTracedHit met = lit_hit(rays, sceneUBO, s, leg, hit.distance, DispatchRaysIndex().xy);

    // The clouds' depth needs every primary hit's distance, an unlit one's too.
    payload.hit_t = met.distance;
    payload.is_hit = 1.0;
    payload.coverage = met.coverage;
    payload.hit_value = met.light;
    payload.flags = (met.lit ? CAMERA_LIT : 0u) | (met.glass ? CAMERA_GLASS : 0u) | (met.frosted ? CAMERA_FROSTED : 0u)
                    | (met.way.crossed ? CAMERA_CROSSED : 0u);
    payload.onward_origin = met.way.origin;
    payload.onward_direction = met.way.direction;
    payload.onward_left = met.way.left;
    payload.onward_absorption = met.way.absorption;
}
