import scene_types;
import drawn_sky;
import photo_sky;
import shared_constants;
import sky_view;

// What the sky pass draws, for the traced modes' camera rays: the cube map, the computed sky or the disabled sky's navy.

[vk::binding(SKYBOX_CUBEMAP_BINDING, 1)] SamplerCube skyboxCubemap;
[vk::binding(SKY_VIEW_BINDING, 1)] Texture2D<float4> skyView;

struct SkyViewTexture : ISkyViewTexels
{
    float3 texel(int2 at)
    {
        return skyView.Load(int3(at, 0)).rgb;
    }
};

// Along `dir`, before the fog; `mode` is drawn_sky's, and `yaw` turns the photo sky about up.
float3 drawn_camera_sky(SceneUBO ubo, float mode, float yaw, float3 dir)
{
    // Never the procedural sky, so drawn_sky gets no light for it: without faces the cube map holds AnalyticSky.hpp's bake.
    float3 towards = normalize(dir);
    float3 image;
    if (sky_is_computed(mode))
    {
        SkyViewTexture texels;
        image = computed_sky(texels, towards, normalize(-ubo.dirLight.direction.xyz),
            ubo.dirLight.color.rgb * ubo.dirLight.color.w, ubo.sunDisk.x);
    }
    else
        image = skyboxCubemap.SampleLevel(turn_about_up(towards, yaw), 0.0).rgb;
    return drawn_sky(mode, image, dir, float3(0.0, 1.0, 0.0), 0.0);
}
