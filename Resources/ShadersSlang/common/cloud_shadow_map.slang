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

// The scene UBO's clouds, as the cloud pass unpacks them.
Clouds scene_clouds(SceneUBO ubo)
{
    CloudParams params;
    params.cloudMeshScale = ubo.cloudMeshScale;
    params.cloudMeshOffset = ubo.cloudMeshOffset;
    params.cloudParameters = ubo.cloudParameters;
    params.cloudLightMarch = ubo.cloudLightMarch;
    return cloud_unpack(params);
}

float3 scene_towards_sun(SceneUBO ubo)
{
    return normalize(-ubo.dirLight.direction.xyz);
}

// The share of the sun the clouds let through to a world point; exactly 1 while they cast no shadow.
float scene_cloud_transmittance(SceneUBO ubo, float3 position)
{
    if (ubo.cloudShadow.x < 0.5)
        return 1.0;
    EngineCloudShadowTexels texels;
    return cloud_sun_transmittance(texels, scene_clouds(ubo), scene_towards_sun(ubo), position);
}

// The share of the sky's light they let through to a surface facing `n`, for the raster and ray-traced ambient.
float scene_cloud_ambient(SceneUBO ubo, float3 position, float3 n)
{
    if (ubo.cloudShadow.x < 0.5)
        return 1.0;
    EngineCloudShadowTexels texels;
    return cloud_ambient_transmittance(texels, scene_clouds(ubo), scene_towards_sun(ubo), position, n);
}

// The same along one ray of the path tracer.
float scene_cloud_sky(SceneUBO ubo, float3 origin, float3 dir)
{
    if (ubo.cloudShadow.x < 0.5)
        return 1.0;
    EngineCloudShadowTexels texels;
    return cloud_sky_transmittance(texels, scene_clouds(ubo), scene_towards_sun(ubo), origin, dir);
}
