import scene_types;
import material_fetch;
import material_rules;
import base_color;
import material_textures;
import mesh_instances;

// Defined by shadow_map_uniform_index.slang, the build for a device without non-uniform indexing.
#if defined(KATAGLYPHIS_UNIFORM_TEXTURE_INDEX)
export static const bool kUniformTextureIndex = true;
#else
export static const bool kUniformTextureIndex = false;
#endif
// Defined by shadow_map_draw_textures.slang, the build for a device that cannot index a texture array.
#if defined(KATAGLYPHIS_DRAW_TEXTURE_SET)
export static const bool kDrawTextureSet = true;
#else
export static const bool kDrawTextureSet = false;
#endif

// Single-pass layered cascades: SV_ViewID is the cascade index.

[vk::binding(1, 1)] ConstantBuffer<float4x4[CASCADE_COUNT]> lightSpaceMatrices;

struct ShadowPushConstants
{
    float4x4 model;
    uint objectIndex;
    uint instanced;
    InstanceRows* instances;
};
[[vk::push_constant]] ShadowPushConstants pc;

struct ShadowVsOut
{
    [vk::invariant] float4 svPosition : SV_Position;
    float4 fragUV : TEXCOORD0;
    float fragAlpha : TEXCOORD1;
};

[shader("vertex")]
ShadowVsOut shadow_vs_main(
    float3 pos : POSITION,
    [[vk::location(2)]] float4 color : COLOR,
    [[vk::location(3)]] float2 tex_coords : TEXCOORD0,
    [[vk::location(5)]] float2 tex_coords1 : TEXCOORD1,
    uint viewId : SV_ViewID,
    uint instance : SV_VulkanInstanceID)
{
    ShadowVsOut o;
    uint cascade = min(viewId, uint(CASCADE_COUNT - 1));
    o.fragUV = uv_sets(tex_coords, tex_coords1);
    o.fragAlpha = color.a;
    o.svPosition = mul(mul(lightSpaceMatrices[cascade], placed_model(pc.model, pc.instanced, pc.instances, instance)), float4(pos, 1.0));
    return o;
}

// Punctual-light cubes: SV_ViewID is the face; the dynamic offset picks the light's six face matrices.
[vk::binding(2, 1)] ConstantBuffer<float4x4[6]> cubeFaceMatrices;

[shader("vertex")]
ShadowVsOut cube_shadow_vs_main(
    float3 pos : POSITION,
    [[vk::location(2)]] float4 color : COLOR,
    [[vk::location(3)]] float2 tex_coords : TEXCOORD0,
    [[vk::location(5)]] float2 tex_coords1 : TEXCOORD1,
    uint viewId : SV_ViewID,
    uint instance : SV_VulkanInstanceID)
{
    ShadowVsOut o;
    o.fragUV = uv_sets(tex_coords, tex_coords1);
    o.fragAlpha = color.a;
    o.svPosition = mul(mul(cubeFaceMatrices[min(viewId, 5u)], placed_model(pc.model, pc.instanced, pc.instances, instance)), float4(pos, 1.0));
    return o;
}

void discard_cut_out(ShadowVsOut In, uint primitiveID)
{
    ObjectDescription obj = fetch_object_description(pc.objectIndex);
    ObjMaterial material = fetch_material(obj, primitiveID);

    // Only MASK materials alpha-test; OPAQUE and BLEND cast unchanged.
    if (material.alphaMode == ALPHA_MASK)
    {
        // map_d alpha feeds both branches' material_masked_out(), so it is sampled once up front.
        float alphaTexSample = 1.0;
        if (material.alphaTextureID >= 0)
        {
            alphaTexSample = sample_alpha(obj, material, In.fragUV, 0.0);
        }

        if (material.textureID >= 0)
        {
            float alpha = sample_base_color(obj, material, In.fragUV).a;
            if (material_masked_out(material, alpha * In.fragAlpha * alphaTexSample)) discard;
        }
        else
        {
            if (material_masked_out(material, In.fragAlpha * alphaTexSample)) discard;
        }
    }
}

[shader("fragment")]
void shadow_fs_main(ShadowVsOut In, uint primitiveID : SV_PrimitiveID)
{
    discard_cut_out(In, primitiveID);
}

// The part an editor picked, for OxidANT's outline.slang: pc.model holds its whole way to clip space.
[shader("vertex")]
ShadowVsOut silhouette_vs_main(
    float3 pos : POSITION,
    [[vk::location(2)]] float4 color : COLOR,
    [[vk::location(3)]] float2 tex_coords : TEXCOORD0,
    [[vk::location(5)]] float2 tex_coords1 : TEXCOORD1)
{
    ShadowVsOut o;
    o.fragUV = uv_sets(tex_coords, tex_coords1);
    o.fragAlpha = color.a;
    o.svPosition = mul(pc.model, float4(pos, 1.0));
    return o;
}

[shader("fragment")]
float4 silhouette_fs_main(ShadowVsOut In, uint primitiveID : SV_PrimitiveID) : SV_Target
{
    discard_cut_out(In, primitiveID);
    return float4(1.0);
}
