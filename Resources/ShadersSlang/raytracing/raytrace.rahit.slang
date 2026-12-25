import scene_types;
import rt_types;
import alpha_test;
import blend_chance;

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

// Also runs for the shadow ray, whose payload is a `bool`, so it must never touch `payload`: the ray's flags name it.

[shader("anyhit")]
void rahit_main(
    inout HitPayload payload,
    in BuiltInTriangleIntersectionAttributes attribs)
{
    AlphaCandidate candidate;
    // Per-mesh object description: same lookup as rchit_main.
    candidate.object = InstanceID() + GeometryIndex();
    candidate.primitive = PrimitiveIndex();
    candidate.barycentrics = attribs.barycentrics;
    candidate.front_face = HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE;
    // Neither of the two choices below leaves anything to chance.
    candidate.place = 0u;

    // The camera's ray meets what raster draws, a light's ray every blended surface.
    bool shadow = (RayFlags() & RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH) != 0u;
    if (alpha_lets_through(candidate, shadow ? MEETS_EVERY_BLEND : MEETS_SEEN_BLENDS))
    {
        IgnoreHit();
    }
}
