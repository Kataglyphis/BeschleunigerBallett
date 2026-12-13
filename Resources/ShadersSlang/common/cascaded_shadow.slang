import cascade_visibility;
import scene_types;

// Imports scene_types, not rt_types, to keep ray tracing capabilities out of rasterization shaders.

// Comparison sampler: each SampleCmpLevelZero is a bilinear 2x2 PCF tap, blending visibility rather than depth.
[vk::binding(SHADOW_MAP_BINDING, 0)] Sampler2DArrayShadow directionalShadowMaps;

// One cascade's layer of the map.
struct CombinedTaps : IShadowTaps
{
    float layer;

    // Out-of-map taps count as lit: the sampler clamps to edge, and its hard-coded black border reads as shadow.
    float lit(float2 uv, float reference)
    {
        return (uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0)
          ? directionalShadowMaps.SampleCmpLevelZero(float3(uv, layer), reference)
          : 1.0;
    }
};

// The scene UBO's cascade matrices, read in place.
struct UboCascadeSpaces : ICascadeSpaces
{
    ConstantBuffer<SceneUBO> ubo;

    float4x4 light_space(int cascade)
    {
        return ubo.cascadeLightSpaceMatrices[cascade];
    }
};

// Fraction of direct light blocked: 0 = fully lit, 1 = fully shadowed.
float calc_cascaded_shadow(float3 worldPos, float3 N, float3 L, ConstantBuffer<SceneUBO> sceneUBO)
{
    // Second clamp after the host's, so a stray write cannot index cascadeLightSpaceMatrices out of bounds.
    int cascadeCount = clamp(int(sceneUBO.numCascades), 0, CASCADE_COUNT);
    float fragDistance = dot(worldPos - sceneUBO.cam_pos.xyz, normalize(sceneUBO.view_dir.xyz));
    UboCascadeSpaces spaces = { sceneUBO };
    CascadeSearch found = find_cascade(spaces, worldPos, fragDistance, sceneUBO.cascadeSplits.xy, cascadeCount);
    if (found.cascade < 0) return 0.0;

    // Second clamp after the host's: zero iterations would read as fully shadowed.
    int radius = clamp(int(sceneUBO.pcfRadius), 0, MAX_PCF_RADIUS);
    uint shadowWidth, shadowHeight, shadowLayers;
    directionalShadowMaps.GetDimensions(shadowWidth, shadowHeight, shadowLayers);
    float2 texelSize = 1.0 / float2(float(shadowWidth), float(shadowHeight));
    CombinedTaps taps = { float(found.cascade) };
    return 1.0 - cascade_visibility(taps, spaces.light_space(found.cascade), found.hit, N, max(dot(N, L), 0.0),
        sceneUBO.cascadeBiasScales[found.cascade], texelSize, radius);
}
