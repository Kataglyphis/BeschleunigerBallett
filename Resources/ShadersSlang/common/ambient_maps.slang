import scene_types;
import ambient;
import sky_visibility;
import surface_lighting;

// The environment AmbientMaps bakes from the drawn skybox, read through OxidANT's layered_ambient as Rust's passes read theirs.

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

// The baked maps' light or the analytic sky's, as far as the surface sees the sky, the diffuse part from about `bent`.
float3 scene_sky_ambient(SceneUBO ubo, float3 position, float3 n, float3 v, float3 albedo, float metallic,
    float roughness, float4 reflectance, float2 energy, SurfaceLayers layers, float3 bent)
{
    EngineAmbientMaps maps;
    maps.prefilteredTopMip = ubo.iblParams.y;
    EngineSkyVisibility volume;
    return layered_ambient(maps, ubo.iblParams.x > 0.5, ubo.iblParams.z, ubo.skyGround.rgb, volume, ubo.skyVisibility,
        position, n, v, albedo, metallic, roughness, reflectance, energy, layers, bent);
}

// What of it a surface without layers mirrors, before its material.
SkyLight scene_mirrored_sky(SceneUBO ubo, float3 position, float3 n, float3 v, float roughness, float2 energy)
{
    EngineAmbientMaps maps;
    maps.prefilteredTopMip = ubo.iblParams.y;
    EngineSkyVisibility volume;
    return surface_sky(maps, ubo.iblParams.x > 0.5, ubo.iblParams.z, ubo.skyGround.rgb, volume, ubo.skyVisibility,
        position, n, v, roughness, energy, no_layers(), n);
}
