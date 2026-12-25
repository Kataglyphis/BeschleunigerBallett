import alpha_test;
import path_integrator;
import ray_traversal;
import shared_constants;

// The rays of a device with VK_KHR_ray_query: the hardware walks the acceleration structures.

[vk::binding(TLAS_BINDING, 1)] RaytracingAccelerationStructure TLAS;

RayDesc ray_desc(TracedSegment segment)
{
    RayDesc ray;
    ray.Origin = segment.origin;
    ray.Direction = segment.direction;
    ray.TMin = segment.tmin;
    ray.TMax = segment.tmax;
    return ray;
}

struct RayQueries : IRayTraversal
{
    bool closest_hit(TracedSegment segment, out RayHit hit)
    {
        RayQuery<0> query;
        query.TraceRayInline(TLAS, 0, 0xFFu, ray_desc(segment));
        commit_unmasked_candidates(query, segment.blends);
        hit = {};
        if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            return false;
        // The instance's id is its model's first mesh; without the geometry index a multi-mesh hit reads mesh 0.
        hit.object = query.CommittedInstanceID() + query.CommittedGeometryIndex();
        hit.place = query.CommittedInstanceIndex();
        hit.primitive = query.CommittedPrimitiveIndex();
        hit.barycentrics = query.CommittedTriangleBarycentrics();
        hit.distance = query.CommittedRayT();
        hit.object_to_world = query.CommittedObjectToWorld3x4();
        hit.world_to_object = query.CommittedWorldToObject3x4();
        hit.front_face = query.CommittedTriangleFrontFace();
        return true;
    }
    bool any_hit(TracedSegment segment)
    {
        // Not forced opaque: the search ends at the first committed hit, so masked-out candidates are skipped.
        RayQuery<0> query;
        query.TraceRayInline(TLAS, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray_desc(segment));
        commit_unmasked_candidates(query, segment.blends);
        return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    }
};
