import path_integrator;

// What the traced shaders ask of a scene's rays, whether the hardware walks them (ray_queries.slang) or bvh_rays.slang.

// The triangle a ray met, and where its mesh stands.
struct RayHit
{
    // The ObjectDescription's index: the mesh among the whole scene's.
    uint object;
    uint primitive;
    float2 barycentrics;
    // Along the segment's direction.
    float distance;
    float3x4 object_to_world;
    float3x4 world_to_object;
    // By the winding in the mesh's own space, counter-clockwise the front.
    bool front_face;
};

interface IShadowRays
{
    // Whether anything lies on the segment, MASK cut-outs alpha-tested; the first hit found ends the search.
    bool any_hit(TracedSegment segment);
}

interface IRayTraversal : IShadowRays
{
    // The closest triangle on the segment, MASK cut-outs alpha-tested; false, with `hit` empty, when there is none.
    bool closest_hit(TracedSegment segment, out RayHit hit);
}
