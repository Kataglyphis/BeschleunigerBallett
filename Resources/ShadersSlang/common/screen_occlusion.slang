import gtao;
import scene_types;
import surface_lighting;

// SsaoStage's half-size target: the occlusion (x), which dims the ambient light alone, and its surfaces' nearness (y).
[vk::binding(SSAO_BINDING, 0)] Texture2D<float4> ssaoOcclusion;

struct SceneOcclusionTexels : IGtaoTexels
{
    float2 occlusion(int2 texel)
    {
        return ssaoOcclusion.Load(int3(texel, 0)).xy;
    }
};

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
