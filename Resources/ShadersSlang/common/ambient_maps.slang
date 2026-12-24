import scene_types;
import ambient;
import sky_visibility;

// The environment AmbientMaps bakes from the drawn skybox, read through OxidANT's sky_ambient as Rust's passes read theirs.

[vk::binding(IBL_IRRADIANCE_BINDING, 0)] SamplerCube iblIrradiance;
[vk::binding(IBL_PREFILTERED_BINDING, 0)] SamplerCube iblPrefiltered;
[vk::binding(IBL_BRDF_LUT_BINDING, 0)] Sampler2D iblBrdfLut;
[vk::binding(SKY_VISIBILITY_BINDING, 0)] Sampler3D skyVisibility;

// Explicit levels throughout, so the ray-tracing stages, which have no derivatives, read them too.
struct EngineAmbientMaps : IAmbientMaps
{
    float prefilteredTopMip;

    float3 irradiance(float3 n)
    {
        return iblIrradiance.SampleLevel(n, 0.0).rgb;
    }
    float3 reflection(float3 r, float roughness)
    {
        return iblPrefiltered.SampleLevel(r, roughness * prefilteredTopMip).rgb;
    }
    float2 energy(float nDotV, float roughness)
    {
        return iblBrdfLut.SampleLevel(float2(nDotV, roughness), 0.0).rg;
    }
};

struct EngineSkyVisibility : ISkyVisibility
{
    float4 texel(float3 place)
    {
        return skyVisibility.SampleLevel(place, 0.0);
    }
};

// The light of the baked maps, or of the analytic sky without them, as far as the scene lets the surface see the sky.
float3 scene_sky_ambient(SceneUBO ubo, float3 position, float3 n, float3 v, float3 albedo, float metallic,
    float roughness, float4 reflectance, float2 energy)
{
    EngineAmbientMaps maps;
    maps.prefilteredTopMip = ubo.iblParams.y;
    EngineSkyVisibility volume;
    SkySeen seen = sky_seen(volume, ubo.skyVisibility, position, n, v, roughness);
    return sky_ambient(maps, ubo.iblParams.x > 0.5, ubo.iblParams.z, ubo.skyGround.rgb, n, v, albedo, metallic, roughness,
        reflectance, energy, seen);
}
