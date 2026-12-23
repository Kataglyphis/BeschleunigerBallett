import cascade_visibility;
import scene_types;

// Imports scene_types, not rt_types, to keep ray tracing capabilities out of rasterization shaders.

// Comparison sampler: each SampleCmpLevelZero is a bilinear 2x2 PCF tap, blending visibility rather than depth.
[vk::binding(SHADOW_MAP_BINDING, 0)] Sampler2DArrayShadow directionalShadowMaps;

// The scene UBO's cascades, read in place, over the map.
struct UboCascadeMap : ICascadeMap
{
    ConstantBuffer<SceneUBO> ubo;

    float4x4 light_space(int cascade)
    {
        return ubo.cascadeLightSpaceMatrices[cascade];
    }

    // Out-of-map taps count as lit: the sampler clamps to edge, and its hard-coded black border reads as shadow.
    float lit(int cascade, float2 uv, float reference)
    {
        return (uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0)
          ? directionalShadowMaps.SampleCmpLevelZero(float3(uv, float(cascade)), reference)
          : 1.0;
    }

    float depth(int cascade, float2 uv)
    {
        if (uv.x < 0.0 || uv.x >= 1.0 || uv.y < 0.0 || uv.y >= 1.0)
            return 1.0;
        uint width, height, layers;
        directionalShadowMaps.GetDimensions(width, height, layers);
        return directionalShadowMaps.Load(int4(int2(uv * float2(float(width), float(height))), cascade, 0));
    }

    float bias_scale(int cascade)
    {
        return ubo.cascadeBiasScales[cascade];
    }

    float2 texel()
    {
        uint width, height, layers;
        directionalShadowMaps.GetDimensions(width, height, layers);
        return 1.0 / float2(float(width), float(height));
    }
};

// Fraction of direct light blocked: 0 = fully lit, 1 = fully shadowed.
float calc_cascaded_shadow(float3 worldPos, float3 N, float3 L, ConstantBuffer<SceneUBO> sceneUBO)
{
    // Second clamp after the host's, so a stray write cannot index cascadeLightSpaceMatrices out of bounds.
    int cascadeCount = clamp(int(sceneUBO.numCascades), 0, CASCADE_COUNT);
    float fragDistance = dot(worldPos - sceneUBO.cam_pos.xyz, normalize(sceneUBO.view_dir.xyz));
    // Second clamp after the host's: zero iterations would read as fully shadowed.
    int radius = clamp(int(sceneUBO.pcfRadius), 0, MAX_PCF_RADIUS);
    UboCascadeMap map = { sceneUBO };
    return 1.0 - cascaded_visibility(map, worldPos, fragDistance, sceneUBO.cascadeSplits.xy, cascadeCount, N,
        max(dot(N, L), 0.0), radius, sceneUBO.sunDisk.x);
}
