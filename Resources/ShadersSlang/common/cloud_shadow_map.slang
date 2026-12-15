import cloud_shadow;
import scene_types;
import volumetric_clouds;

// The cloud stage's bake (compute/cloud_shadow_pass.slang), unfilterable, so cloud_shadow.slang blends its texels itself.
[vk::binding(CLOUD_SHADOW_BINDING, 0)] Texture2D<float> cloudShadowMap;

struct EngineCloudShadowTexels : ICloudShadowTexels
{
    float optical_depth(int2 texel)
    {
        return cloudShadowMap.Load(int3(texel, 0));
    }
};

// The share of the sun the clouds let through to a world point; exactly 1 while they cast no shadow.
float scene_cloud_transmittance(SceneUBO ubo, float3 position)
{
    if (ubo.cloudShadow.x < 0.5)
        return 1.0;
    CloudParams params;
    params.cloudMeshScale = ubo.cloudMeshScale;
    params.cloudMeshOffset = ubo.cloudMeshOffset;
    params.cloudParameters = ubo.cloudParameters;
    params.cloudLightMarch = ubo.cloudLightMarch;
    EngineCloudShadowTexels texels;
    return cloud_sun_transmittance(texels, cloud_unpack(params), normalize(-ubo.dirLight.direction.xyz), position);
}
