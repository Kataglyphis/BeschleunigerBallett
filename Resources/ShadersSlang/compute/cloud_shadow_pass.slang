import cloud_shadow;
import scene_types;
import volumetric_clouds;

// OxidANT's cloud_shadow_bake into the map lit passes read; its own module, as clouds.slang already holds (0, 0).

[vk::binding(0, 0)] RWTexture2D<float> cloudShadowOut;
[vk::binding(1, 0)] Sampler3D noiseTexture;

[vk::binding(1, 1)] ConstantBuffer<SceneUBO> scene;

struct BakeNoise : ICloudNoise
{
    // Explicit LOD: compute has no derivatives, so an implicit-LOD .Sample() fails SPIR-V validation.
    float4 sample_noise(float3 uvw)
    {
        return noiseTexture.SampleLevel(uvw, 0.0);
    }
};

[shader("compute")]
[numthreads(16, 16, 1)]
void cloud_shadow_main(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= uint(CLOUD_SHADOW_EXTENT) || tid.y >= uint(CLOUD_SHADOW_EXTENT))
        return;
    CloudParams params;
    params.cloudMeshScale = scene.cloudMeshScale;
    params.cloudMeshOffset = scene.cloudMeshOffset;
    params.cloudParameters = scene.cloudParameters;
    params.cloudLightMarch = scene.cloudLightMarch;
    BakeNoise noise;
    float3 toLight = normalize(-scene.dirLight.direction.xyz);
    cloudShadowOut[tid.xy] = cloud_shadow_bake(noise, cloud_unpack(params), toLight, tid.xy);
}
