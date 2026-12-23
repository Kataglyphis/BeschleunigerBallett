import cascade_visibility;
import cascaded_shadow;
import cloud_shadow_map;
import fog;
import scene_types;

// The share of the sun's light that reaches the fog over the whole view: a thread walks one column away from the eye.

[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[vk::binding(0, 1)] RWTexture3D<float4> fogSlices;

// The cascades and the clouds' shadow, one tap of each: the volume's own texels blur them wider than a filter would.
struct EngineFogSun : IFogSun
{
    float sunlit(float3 position, float depth)
    {
        float3 l = scene_towards_sun(sceneUBO);
        int count = clamp(int(sceneUBO.numCascades), 0, CASCADE_COUNT);
        UboCascadeMap map = { sceneUBO };
        return cascaded_visibility(map, position, depth, sceneUBO.cascadeSplits.xy, count, l, 1.0, 0, 0.0)
               * scene_cloud_transmittance(sceneUBO, position);
    }
};

struct FogColumn : IFogSlices
{
    int2 column;

    [mutating]
    void store(int slice, float sunlit)
    {
        fogSlices[uint3(uint2(column), uint(slice))] = float4(sunlit);
    }
};

[shader("compute")]
[numthreads(FOG_WORKGROUP, FOG_WORKGROUP, 1)]
void fog_volume_main(uint3 id : SV_DispatchThreadID)
{
    EngineFogSun sun;
    FogColumn slices;
    slices.column = int2(id.xy);
    fog_column(sun, slices, fog_unpack(sceneUBO.fog), slices.column);
}
