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
// A multisampled depth buffer, in place of `source` for the finest level.
[vk::binding(2, 0)] Texture2DMS<float> source_samples;

interface IHiZSource
{
    static float farthest_at(int2 pixel);
}

struct OneDepth : IHiZSource
{
    static float farthest_at(int2 pixel) { return source.Load(int3(pixel, 0)); }
}

// A box can show in one sample of a pixel alone, so only what all of them hide is hidden.
struct SampledDepth : IHiZSource
{
    static float farthest_at(int2 pixel)
    {
        uint width, height, samples;
        source_samples.GetDimensions(width, height, samples);
        float farthest = NEAR_DEPTH;
        for (uint i = 0u; i < samples; ++i) farthest = min(farthest, source_samples.Load(pixel, int(i)));
        return farthest;
    }
}

void build_texel<S : IHiZSource>(uint2 texel)
{
    if (any(texel >= pc_hi_z.size)) return;

    uint2 first = texel * 2u;
    uint2 last = hi_z_last_source(texel, pc_hi_z.size, pc_hi_z.source_size);
    float farthest = NEAR_DEPTH;
    for (uint y = first.y; y <= last.y; ++y)
    {
        for (uint x = first.x; x <= last.x; ++x) farthest = min(farthest, S.farthest_at(int2(x, y)));
    }
    level.Store(texel, farthest);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void hi_z_main(uint3 id : SV_DispatchThreadID)
{
    build_texel<OneDepth>(id.xy);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void hi_z_samples_main(uint3 id : SV_DispatchThreadID)
{
    build_texel<SampledDepth>(id.xy);
}
