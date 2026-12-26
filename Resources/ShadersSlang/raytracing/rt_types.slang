// Ray-tracing-only types, kept out of scene_types.slang so raster shaders never import them.

// Ray payload carried between rgen -> rchit/rmiss.
struct HitPayload
{
    float3 hit_value;
    float is_hit;
    // How far the hit lies along the ray: where the next one starts behind it, and the clouds' depth.
    float hit_t;
    // TracedSurface's: below 1 the next surface shows through.
    float coverage;
};

// Push constants for the ray tracing pass.
struct PushConstantRaytracing
{
    float4 clear_color;
};