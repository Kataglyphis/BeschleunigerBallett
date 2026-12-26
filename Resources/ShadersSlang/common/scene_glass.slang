import glass_view;
import scene_fog;
import scene_types;
import shared_constants;
import surface_lighting;

// What SceneBehindStage took of the frame before its glass; a texel, which nothing reads, while there is none.
[vk::binding(SCENE_BEHIND_BINDING, 0)] Sampler2D sceneBehind;

struct ScenePictureBehind : IPictureBehind
{
    uint3 size()
    {
        uint width, height, levels;
        sceneBehind.GetDimensions(0, width, height, levels);
        return uint3(width, height, levels);
    }
    float4 texel(float2 uv, float level)
    {
        return sceneBehind.SampleLevel(uv, level);
    }
};

// What the lit glass `s` at `fragment` (SV_Position) shows of the picture behind it.
float3 scene_light_through(GlobalUBO camera, SceneUBO ubo, SurfacePoint s, float2 energy, float4 fragment)
{
    ScenePictureBehind picture;
    GlassView view = { mul(camera.projection, camera.view), ubo.screenOcclusion.y, fragment,
        through_fog(ubo, float3(0.0), s.position) };
    return seen_through_glass(picture, view, s, normalize(ubo.cam_pos.xyz - s.position), energy);
}
