import path_integrator;
import trace_constants;

// What the traced shaders ask of a scene's rays, whether the hardware walks them (ray_queries.slang) or bvh_rays.slang.

// The triangle a ray met, and where its mesh stands.
struct RayHit
{
    // The ObjectDescription's index: the mesh among the whole scene's.
    uint object;
    // The instance, which tells the places of a shared mesh apart; 0 from the BVH, whose parse bakes every copy.
    uint place;
    uint primitive;
    float2 barycentrics;
    // Along the segment's direction.
    float distance;
    float3x4 object_to_world;
    float3x4 world_to_object;
    // By the winding in the mesh's own space, counter-clockwise the front.
    bool front_face;
};

// A shadow ray's segment, which leaves the surface at `origin`. It reads no texture as wide as its cone.
TracedSegment shadow_segment(float3 origin, float3 direction, float reach, uint blends)
{
    TracedSegment towards;
    towards.origin = origin;
    towards.tmin = TRACE_TMIN;
    towards.direction = direction;
    towards.tmax = reach;
    towards.cone.width = 0.0;
    towards.cone.spread = 0.0;
    towards.blends = blends;
    return towards;
}

interface IShadowRays
{
    // Whether the segment's ray meets anything, MASK cut-outs alpha-tested; the first hit found ends the search.
    bool any_hit(TracedSegment segment);
}

interface IRayTraversal : IShadowRays
{
    // The closest triangle that the segment's ray meets; false, with `hit` empty, when there is none.
    bool closest_hit(TracedSegment segment, out RayHit hit);
}
