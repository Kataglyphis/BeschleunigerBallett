import box_cull;
import scene_depth;

// One level of the depth pyramid that box_cull.slang's hi_z_* read: under each texel the farthest depth of its source.

// Hand-mirrored by CullUniforms.hpp.
struct PushConstantHiZ
{
    uint2 size;
    uint2 source_size;
};
[[vk::push_constant]] PushConstantHiZ pc_hi_z;

// The depth buffer for the finest level, else the level above.
[vk::binding(0, 0)] Texture2D<float> source;
[vk::binding(1, 0)] [format("r32f")] WTexture2D<float> level;

[shader("compute")]
[numthreads(8, 8, 1)]
void hi_z_main(uint3 id : SV_DispatchThreadID)
{
    uint2 texel = id.xy;
    if (any(texel >= pc_hi_z.size)) return;

    uint2 first = texel * 2u;
    uint2 last = hi_z_last_source(texel, pc_hi_z.size, pc_hi_z.source_size);
    float farthest = NEAR_DEPTH;
    for (uint y = first.y; y <= last.y; ++y)
    {
        for (uint x = first.x; x <= last.x; ++x) farthest = min(farthest, source.Load(int3(int2(x, y), 0)));
    }
    level.Store(texel, farthest);
}
