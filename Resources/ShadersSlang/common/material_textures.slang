import scene_types;
import base_color;
import emission;
import material_rules;
import gltf_material;
import ray_cone;

// Ray tracing callers must use the `_over` helpers, or `_lod0` in an any-hit test. See docs/source/shader-modules.md.

// Indexed only through material_texture_index: triangles of one draw, rays and bounces each pick their own slot.
[vk::binding(TEXTURES_BINDING, 0)] Texture2D<float4> textures[MAX_TEXTURE_COUNT];
[vk::binding(SAMPLER_BINDING, 0)] SamplerState textureSamplers[MAX_TEXTURE_COUNT];

// The draw's own textures, which only the *_draw_textures twins keep; a slot its material leaves empty is never read.
[vk::binding(DRAW_BASE_COLOR_BINDING, DRAW_TEXTURE_SET)] Sampler2D drawBaseColor;
[vk::binding(DRAW_ALPHA_BINDING, DRAW_TEXTURE_SET)] Sampler2D drawAlpha;
[vk::binding(DRAW_NORMAL_BINDING, DRAW_TEXTURE_SET)] Sampler2D drawNormal;
[vk::binding(DRAW_METALLIC_ROUGHNESS_BINDING, DRAW_TEXTURE_SET)] Sampler2D drawMetallicRoughness;
[vk::binding(DRAW_EMISSIVE_BINDING, DRAW_TEXTURE_SET)] Sampler2D drawEmissive;
[vk::binding(DRAW_OCCLUSION_BINDING, DRAW_TEXTURE_SET)] Sampler2D drawOcclusion;

// Every entry module exports it; true only in a *_uniform_index twin, for a device without non-uniform indexing.
extern static const bool kUniformTextureIndex;
// Every entry module exports it; true only in a *_draw_textures twin, for a device that cannot index the arrays at all.
extern static const bool kDrawTextureSet;

// Linking folds it to the bare slot or NonUniformResourceIndex, whose capability not every device offers.
[ForceInline]
int material_texture_index(int slot)
{
    return kUniformTextureIndex ? slot : NonUniformResourceIndex(slot);
}

// The raster paths' sample of a material texture: the draw's own, or the arrays' at `slot`; linking drops the other.
[ForceInline]
float4 sample_material_texture(Sampler2D own, int slot, float2 uv, float bias)
{
    if (kDrawTextureSet) { return own.SampleBias(uv, bias); }
    return textures[material_texture_index(slot)].SampleBias(textureSamplers[material_texture_index(slot)], uv, bias);
}

// A ray's sample of the arrays' texture at `slot`, over the ellipse it covers: a ray has no pixels beside it to ask.
[ForceInline]
float4 sample_material_texture_over(int slot, float2 uv, float2 across, float2 along)
{
    uint width;
    uint height;
    textures[material_texture_index(slot)].GetDimensions(width, height);
    ConeTaps taps = cone_taps(across, along, float2(width, height));
    float4 sum = float4(0.0);
    for (uint i = 0u; i < taps.count; i++)
    {
        float2 at = uv + taps.first + taps.step * float(i);
        sum += textures[material_texture_index(slot)].SampleLevel(textureSamplers[material_texture_index(slot)], at, taps.level);
    }
    return sum / float(taps.count);
}

float4 sample_base_color(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    return sample_material_texture(drawBaseColor, resolve_texture_slot(obj, material), base_color_uv(texCoords, material), bias);
}

float3 sample_base_color_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    float2 offset = base_color_uv(float4(0.0), material);
    return sample_material_texture_over(resolve_texture_slot(obj, material), base_color_uv(texCoords, material),
        base_color_uv(reach.across, material) - offset, base_color_uv(reach.along, material) - offset).xyz;
}

// The shadow casters' cut-out, at the level the shadow map's own derivatives give.
float4 sample_base_color(ObjectDescription obj, ObjMaterial material, float4 texCoords)
{
    float2 uv = base_color_uv(texCoords, material);
    if (kDrawTextureSet) { return drawBaseColor.Sample(uv); }
    int textureId = resolve_texture_slot(obj, material);
    return textures[material_texture_index(textureId)].Sample(textureSamplers[material_texture_index(textureId)], uv);
}

// map_d cut-out slot; callers guard alphaTextureID >= 0 because the miss-case default differs per call site.
float sample_alpha_lod0(ObjectDescription obj, ObjMaterial material, float4 texCoords)
{
    int alphaTexId = resolve_texture_slot(obj, material.alphaTextureID);
    return textures[material_texture_index(alphaTexId)].SampleLevel(textureSamplers[material_texture_index(alphaTexId)], alpha_uv(texCoords, material), 0.0).r;
}

// `bias` shifts the level: a temporally upscaled scene reads finer ones than its size asks for.
float sample_alpha(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    int alphaTexId = resolve_texture_slot(obj, material.alphaTextureID);
    return sample_material_texture(drawAlpha, alphaTexId, alpha_uv(texCoords, material), bias).r;
}

float3 sample_normal_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    // A slot's uv is affine: without its offset it moves a step as it moves the coordinate.
    float2 offset = normal_uv(float4(0.0), material);
    return sample_material_texture_over(resolve_texture_slot(obj, material.normalTextureID), normal_uv(texCoords, material),
        normal_uv(reach.across, material) - offset, normal_uv(reach.along, material) - offset).xyz;
}

float3 sample_normal(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    int normalTexId = resolve_texture_slot(obj, material.normalTextureID);
    return sample_material_texture(drawNormal, normalTexId, normal_uv(texCoords, material), bias).xyz;
}

float4 sample_metallic_roughness_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    float2 offset = metallic_roughness_uv(float4(0.0), material);
    return sample_material_texture_over(resolve_texture_slot(obj, material.metallicRoughnessTextureID), metallic_roughness_uv(texCoords, material),
        metallic_roughness_uv(reach.across, material) - offset, metallic_roughness_uv(reach.along, material) - offset);
}

float4 sample_metallic_roughness(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    int metallicRoughnessTexId = resolve_texture_slot(obj, material.metallicRoughnessTextureID);
    return sample_material_texture(drawMetallicRoughness, metallicRoughnessTexId, metallic_roughness_uv(texCoords, material), bias);
}

float3 sample_emissive_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    float2 offset = emissive_uv(float4(0.0), material);
    return sample_material_texture_over(resolve_texture_slot(obj, material.emissiveTextureID), emissive_uv(texCoords, material),
        emissive_uv(reach.across, material) - offset, emissive_uv(reach.along, material) - offset).xyz;
}

float3 sample_emissive(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    int emissiveTexId = resolve_texture_slot(obj, material.emissiveTextureID);
    return sample_material_texture(drawEmissive, emissiveTexId, emissive_uv(texCoords, material), bias).xyz;
}

float sample_occlusion_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    float2 offset = occlusion_uv(float4(0.0), material);
    return sample_material_texture_over(resolve_texture_slot(obj, material.occlusionTextureID), occlusion_uv(texCoords, material),
        occlusion_uv(reach.across, material) - offset, occlusion_uv(reach.along, material) - offset).r;
}

float sample_occlusion(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    int occlusionTexId = resolve_texture_slot(obj, material.occlusionTextureID);
    return sample_material_texture(drawOcclusion, occlusionTexId, occlusion_uv(texCoords, material), bias).r;
}

// How much of the sky reaches the point; 1 without an occlusion map.
float resolved_occlusion_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    if (material.occlusionTextureID < 0) { return 1.0; }
    return material_occlusion(material.occlusionStrength, sample_occlusion_over(obj, material, texCoords, reach));
}

float resolved_occlusion(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    if (material.occlusionTextureID < 0) { return 1.0; }
    return material_occlusion(material.occlusionStrength, sample_occlusion(obj, material, texCoords, bias));
}

float3 resolved_emission_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    float3 sampled = float3(1.0);
    if (material.emissiveTextureID >= 0)
    {
        sampled = sample_emissive_over(obj, material, texCoords, reach);
    }
    return material_emission(material, sampled);
}

float3 resolved_emission(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    float3 sampled = float3(1.0);
    if (material.emissiveTextureID >= 0)
    {
        sampled = sample_emissive(obj, material, texCoords, bias);
    }
    return material_emission(material, sampled);
}

float2 resolved_metallic_roughness_over(ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    if (material.metallicRoughnessTextureID < 0)
    {
        return material_metallic_roughness(material, float4(1.0));
    }
    float4 mrSample = sample_metallic_roughness_over(obj, material, texCoords, reach);
    return material_metallic_roughness(material, mrSample);
}

float2 resolved_metallic_roughness(ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    if (material.metallicRoughnessTextureID < 0)
    {
        return material_metallic_roughness(material, float4(1.0));
    }
    float4 mrSample = sample_metallic_roughness(obj, material, texCoords, bias);
    return material_metallic_roughness(material, mrSample);
}

// geometricNormal as authored, never pre-flipped; frontFace false turns the result for a doubleSided back face.
float3 resolved_normal_over(float3 geometricNormal, float4 tangent, bool frontFace, ObjectDescription obj, ObjMaterial material, float4 texCoords, UvFootprint reach)
{
    if (material.normalTextureID < 0) { return frontFace ? geometricNormal : -geometricNormal; }
    float3 sampled = sample_normal_over(obj, material, texCoords, reach);
    return apply_normal_map(normalize(geometricNormal), tangent, tangent_space_normal(sampled, material.normalScale), frontFace);
}

float3 resolved_normal(float3 geometricNormal, float4 tangent, bool frontFace, ObjectDescription obj, ObjMaterial material, float4 texCoords, float bias)
{
    if (material.normalTextureID < 0) { return frontFace ? geometricNormal : -geometricNormal; }
    float3 sampled = sample_normal(obj, material, texCoords, bias);
    return apply_normal_map(normalize(geometricNormal), tangent, tangent_space_normal(sampled, material.normalScale), frontFace);
}
