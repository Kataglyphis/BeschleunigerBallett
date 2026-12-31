import ray_traversal;

// Ray-tracing-only types, kept out of scene_types.slang so raster shaders never import them.

// HitPayload::flags: what rgen asks of the hit, then what the hit says of the surface.
static const uint CAMERA_WANTS_LIGHT = 1u;
static const uint CAMERA_LIT = 1u;
static const uint CAMERA_GLASS = 2u;
static const uint CAMERA_FROSTED = 4u;
static const uint CAMERA_CROSSED = 8u;

// Ray payload carried between rgen -> rchit/rmiss: how the ray was sent, then what it met, as ray_traced.slang has them.
struct HitPayload
{
    float2 cone;
    float2 turn;
    // The CAMERA_ bits.
    uint flags;
    float3 hit_value;
    float is_hit;
    // How far the hit lies along the ray: where the next one starts behind it, and the clouds' depth.
    float hit_t;
    // TracedSurface's: below 1 the next surface shows through.
    float coverage;
    // GlassWay's, where the ray goes on through glass.
    float3 onward_origin;
    float3 onward_direction;
    float3 onward_left;
    // On the way in what absorbs before the hit, then GlassWay's.
    float3 onward_absorption;
};

// The shadow ray's between rchit and shadow_rchit or shadow_rmiss: the hit goes back whole, for only light_left knows its light.
struct ShadowPayload
{
    RayHit hit;
    bool found;
};

// Push constants for the ray tracing pass.
struct PushConstantRaytracing
{
    float4 clear_color;
    // drawn_sky's mode and the photo sky's yaw, for a camera ray that ends in the sky behind glass.
    float sky_mode;
    float skybox_yaw;
};