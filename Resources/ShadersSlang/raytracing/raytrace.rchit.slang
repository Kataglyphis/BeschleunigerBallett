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

// The pipeline's own shadow rays, which take the second hit record. Its any-hit stage knows their choice of blended surfaces.
struct PipelineShadowRays : IRayTraversal
{
    bool meets(TracedSegment segment, bool any_hit, out RayHit hit)
    {
        RayDesc shadowRay;
        shadowRay.Origin = segment.origin;
        shadowRay.Direction = segment.direction;
        shadowRay.TMin = segment.tmin;
        shadowRay.TMax = segment.tmax;
        ShadowPayload payload = {};
        TraceRay(TLAS,
            any_hit ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : RAY_FLAG_NONE,
            0xFFu,
            1u, 0u, 1u,   // sbt offset (shadow hit), stride, miss index (shadow miss)
            shadowRay,
            payload);
        hit = payload.hit;
        return payload.found;
    }
};

// The triangle that a closest-hit stage runs for.
RayHit pipeline_hit(BuiltInTriangleIntersectionAttributes attribs)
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
    return hit;
}

[shader("closesthit")]
void shadow_rchit_main(inout ShadowPayload payload, in BuiltInTriangleIntersectionAttributes attribs)
{
    payload.hit = pipeline_hit(attribs);
    payload.found = true;
}

[shader("closesthit")]
void rchit_main(
    inout HitPayload payload,
    in BuiltInTriangleIntersectionAttributes attribs)
{
    RayHit hit = pipeline_hit(attribs);
    CameraLeg leg;
    leg.origin = WorldRayOrigin();
    leg.from = RayTMin();
    leg.direction = WorldRayDirection();
    leg.reach = RayTCurrent();
    leg.cone.width = payload.cone.x;
    leg.cone.spread = payload.cone.y;
    leg.turn = payload.turn;
    leg.medium = payload.onward_absorption;
    leg.wants_light = (payload.flags & CAMERA_WANTS_LIGHT) != 0u;
    TracedSurface s = traced_surface(hit, leg.direction, leg.cone);
    SceneShadows<PipelineShadowRays> shadows;
    RayTracedHit met = lit_hit(shadows, sceneUBO, s, leg, hit.distance, DispatchRaysIndex().xy);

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
