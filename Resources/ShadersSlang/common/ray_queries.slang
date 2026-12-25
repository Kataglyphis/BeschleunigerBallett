import scene_types;
import alpha_test;
import material_fetch;
import path_integrator;
import ray_traversal;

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

// Commits every candidate a MASK cut-out keeps: with no any-hit stage, a ray query alpha-tests its candidates here.
void commit_unmasked_candidates(inout RayQuery<0> query)
{
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            uint candidateObjIndex = query.CandidateInstanceID() + query.CandidateGeometryIndex();
            ObjectDescription candidateObj = fetch_object_description(candidateObjIndex);
            if (!ray_hit_masked_out(candidateObj, query.CandidatePrimitiveIndex(),
                query.CandidateTriangleBarycentrics()))
            {
                query.CommitNonOpaqueTriangleHit();
            }
        }
    }
}

struct RayQueries : IRayTraversal
{
    bool closest_hit(TracedSegment segment, out RayHit hit)
    {
        RayQuery<0> query;
        query.TraceRayInline(TLAS, 0, 0xFFu, ray_desc(segment));
        commit_unmasked_candidates(query);
        hit = {};
        if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            return false;
        // The instance's id is its model's first mesh; without the geometry index a multi-mesh hit reads mesh 0.
        hit.object = query.CommittedInstanceID() + query.CommittedGeometryIndex();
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
        commit_unmasked_candidates(query);
        return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    }
};
