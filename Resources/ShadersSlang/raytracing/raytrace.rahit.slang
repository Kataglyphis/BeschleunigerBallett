import rt_types;
import alpha_test;
import blend_chance;

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

// Skips the triangle where its alpha lets a ray of that choice through.
void test_alpha(BuiltInTriangleIntersectionAttributes attribs, uint blends)
{
    AlphaCandidate candidate;
    // Per-mesh object description: same lookup as rchit_main.
    candidate.object = InstanceID() + GeometryIndex();
    candidate.primitive = PrimitiveIndex();
    candidate.barycentrics = attribs.barycentrics;
    candidate.front_face = HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE;
    // Neither of the two choices below leaves anything to chance.
    candidate.place = 0u;
    if (alpha_lets_through(candidate, blends))
    {
        IgnoreHit();
    }
}

// The camera's ray meets what raster draws.
[shader("anyhit")]
void rahit_main(inout HitPayload payload, in BuiltInTriangleIntersectionAttributes attribs)
{
    test_alpha(attribs, MEETS_SEEN_BLENDS);
}

// A light's ray meets every blended surface.
[shader("anyhit")]
void shadow_rahit_main(inout ShadowPayload payload, in BuiltInTriangleIntersectionAttributes attribs)
{
    test_alpha(attribs, MEETS_EVERY_BLEND);
}
