import path_integrator;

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

interface IRayTraversal
{
    // The triangle that the ray meets, cut-outs alpha-tested: the closest, or with `any_hit` the first found. Else false, with `hit` empty.
    bool meets(TracedSegment segment, bool any_hit, out RayHit hit);
}
