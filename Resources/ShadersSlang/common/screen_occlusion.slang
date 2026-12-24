import gtao;
import scene_types;
import surface_lighting;

// SsaoStage's half-size target: the occlusion (x) of the ambient light, its surfaces' nearness (y), the sun past contact shadows (z).
[vk::binding(SSAO_BINDING, 0)] Texture2D<float4> ssaoOcclusion;

struct SceneOcclusionTexels : IGtaoTexels
{
    float2 occlusion(int2 texel)
    {
        return ssaoOcclusion.Load(int3(texel, 0)).xy;
    }
};

struct SceneContactTexels : IGtaoTexels
{
    float2 occlusion(int2 texel)
    {
        return ssaoOcclusion.Load(int3(texel, 0)).zy;
    }
};

// The sun's share contact shadows let through to the surface at `depth`: 1 while they are off and on BLEND surfaces.
float scene_contact(SceneUBO ubo, int2 pixel, float depth, bool blended)
{
    if (blended || ubo.screenOcclusion.z <= 0.0) return 1.0;
    uint w, h;
    ssaoOcclusion.GetDimensions(w, h);
    SceneContactTexels texels;
    return gtao_upsample(texels, pixel, int2(int(w), int(h)), gtao_nearness(depth, ubo.screenOcclusion.y));
}

// SSAO on the surface at `depth`, up from half size: 1 while it is off and on BLEND surfaces, whose texel lies behind.
float scene_screen_occlusion(SceneUBO ubo, int2 pixel, float depth, bool blended)
{
    if (blended || ubo.screenOcclusion.x <= 0.0) return 1.0;
    uint w, h;
    ssaoOcclusion.GetDimensions(w, h);
    SceneOcclusionTexels texels;
    float nearness = gtao_nearness(depth, ubo.screenOcclusion.y);
    float occlusion = gtao_upsample(texels, pixel, int2(int(w), int(h)), nearness);
    return screen_space_occlusion(occlusion, ubo.screenOcclusion.x, blended);
}
