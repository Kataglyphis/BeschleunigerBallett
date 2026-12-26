import scene_types;
import ambient_maps;
import material_fetch;
import material_rules;
import base_color;
import brdf;
import cascaded_shadow;
import cloud_shadow_map;
import push_constants;
import raster_geometry;
import material_textures;
import fullscreen;
import gbuffer;
import hdr_safe;
import punctual_lights;
import scene_debug;
import scene_depth;
import scene_fog;
import screen_occlusion;
import specular_aa;
import surface_lighting;
import traced_occlusion;
import vertex_pose;

// Defined by deferred_uniform_index.slang, the build for a device without non-uniform indexing.
#if defined(KATAGLYPHIS_UNIFORM_TEXTURE_INDEX)
export static const bool kUniformTextureIndex = true;
#else
export static const bool kUniformTextureIndex = false;
#endif
// Defined by deferred_draw_textures.slang, the build for a device that cannot index a texture array.
#if defined(KATAGLYPHIS_DRAW_TEXTURE_SET)
export static const bool kDrawTextureSet = true;
#else
export static const bool kDrawTextureSet = false;
#endif

// Deferred geometry pass (writes the G-buffer) and lighting pass.

[[vk::push_constant]] PushConstantRasterizer pc_raster;

// Both passes read these two: a second name on a binding drew Slang's overlap warning.
[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

// OxidANT's gbuffer.slang texels at their attachments.
struct GBufferOut
{
    float4 outNormal : SV_Target0;
    float4 outAlbedo : SV_Target1;
    float4 outMaterial : SV_Target2;
    float4 outDielectric : SV_Target3;
};

[shader("vertex")]
RasterVsOut geometry_vs_main(
    float3 positions : POSITION,
    float3 normal : NORMAL,
    float4 color : COLOR,
    float2 tex_coords : TEXCOORD0,
    float4 tangent : TANGENT,
    float2 tex_coords1 : TEXCOORD1,
    uint instance : SV_VulkanInstanceID)
{
    return raster_geometry_vs(globalUBO, pc_raster, instance, positions, normal, color, tex_coords, tangent, tex_coords1);
}

// For an indirect call's draws, as rasterizer.slang's vs_indirect.
[shader("vertex")]
IndirectVsOut geometry_vs_indirect(
    float3 positions : POSITION,
    float3 normal : NORMAL,
    float4 color : COLOR,
    float2 tex_coords : TEXCOORD0,
    float4 tangent : TANGENT,
    float2 tex_coords1 : TEXCOORD1,
    uint record : SV_VulkanInstanceID)
{
    PushConstantRasterizer own = culled_draw_constants(pc_raster, record);
    IndirectVsOut o;
    o.surface = raster_geometry_vs(globalUBO, own, 0u, positions, normal, color, tex_coords, tangent, tex_coords1);
    o.objectIndex = own.objectIndex;
    o.firstTriangle = own.firstTriangle;
    return o;
}

GBufferOut packed_surface(RasterVsOut In, uint objectIndex, uint triangleIndex, bool isFrontFace)
{
    ObjectDescription obj = fetch_object_description(objectIndex);
    ObjMaterial material = fetch_material(obj, triangleIndex);

    // Only doubleSided materials and an unsure winding disable culling; the lighting pass has no SV_IsFrontFace.
    float3 toCamera = sceneUBO.cam_pos.xyz - In.worldPosition;
    isFrontFace = shows_front(isFrontFace, obj.winding == WINDING_UNSURE, In.shadingNormal, toCamera);
    float mipBias = sceneUBO.screenOcclusion.w;
    float3 n = resolved_normal(normalize(In.shadingNormal), In.worldTangent, isFrontFace, obj, material, In.texCoords, mipBias);
    // Before any discard, after which a neighbour may hold no normal to differ from.
    float3 normalAcross = ddx(n);
    float3 normalDown = ddy(n);

    // map_d alpha feeds both branches' material_masked_out(), so it is sampled once up front.
    float alphaTexSample = 1.0;
    if (material.alphaTextureID >= 0)
    {
        alphaTexSample = sample_alpha(obj, material, In.texCoords, mipBias);
    }

    float4 texColor;
    if (material.textureID >= 0)
    {
        texColor = sample_base_color(obj, material, In.texCoords, mipBias);
        if (material_masked_out(material, texColor.a * In.fragmentColor.a * alphaTexSample)) discard;
        texColor = float4(base_color(material, texColor.rgb), texColor.a);
    }
    else
    {
        if (material_masked_out(material, In.fragmentColor.a * alphaTexSample)) discard;
        texColor = float4(material.diffuse, 1.0);
    }

    texColor.rgb *= In.fragmentColor.rgb;

    SurfacePoint surface;
    surface.position = In.worldPosition;
    surface.n = n;
    float2 metallicRoughness = resolved_metallic_roughness(obj, material, In.texCoords, mipBias);
    surface.albedo = texColor.rgb;
    surface.metallic = metallicRoughness.x;
    surface.roughness = roughness_over_pixel(metallicRoughness.y, normalAcross, normalDown);
    surface.dielectric = material.dielectric;
    surface.occlusion = resolved_occlusion(obj, material, In.texCoords, mipBias);
    // The float16 format keeps emissive strength above 1.0, short of +Inf.
    surface.emissive = hdr_safe(resolved_emission(obj, material, In.texCoords, mipBias));
    // The texels have no room for layers: DeferredRasterizer draws such a mesh again over the lit picture, with fs_main.
    surface.layers = no_layers();
    GBufferTexels t = gbuffer_pack(surface, material.unlit != 0);
    GBufferOut g;
    g.outNormal = t.normalMetallic;
    g.outAlbedo = t.albedoOcclusion;
    g.outMaterial = t.roughnessEmissive;
    g.outDielectric = t.dielectric;
    return g;
}

[shader("fragment")]
GBufferOut geometry_fs_main(RasterVsOut In, uint primitiveID : SV_PrimitiveID, bool isFrontFace : SV_IsFrontFace)
{
    return packed_surface(In, pc_raster.objectIndex, pc_raster.firstTriangle + primitiveID, isFrontFace);
}

[shader("fragment")]
GBufferOut geometry_fs_indirect(IndirectVsOut In, uint primitiveID : SV_PrimitiveID, bool isFrontFace : SV_IsFrontFace)
{
    return packed_surface(In.surface, In.objectIndex, In.firstTriangle + primitiveID, isFrontFace);
}

// --- Deferred lighting pass ---


// Sampled images, texel-fetched at this pixel: the geometry pass is its own vkCmdBeginRendering, not a subpass.
[[vk::binding(GBUFFER_NORMAL_BINDING, 1)]] Texture2D<float4> inNormal;
[[vk::binding(GBUFFER_ALBEDO_BINDING, 1)]] Texture2D<float4> inAlbedo;
[[vk::binding(GBUFFER_MATERIAL_BINDING, 1)]] Texture2D<float4> inMaterial;
[[vk::binding(GBUFFER_DEPTH_BINDING, 1)]] Texture2D<float4> inDepth;
[[vk::binding(GBUFFER_DIELECTRIC_BINDING, 1)]] Texture2D<float4> inDielectric;
[[vk::binding(GBUFFER_OCCLUSION_BINDING, 1)]] StructuredBuffer<uint2> inOcclusion;

// What the frame's rays found of a share at this pixel; only while SceneUBO::sunDisk says that they ran.
float traced_share(int2 texel, uint share)
{
    uint w, h;
    inDepth.GetDimensions(w, h);
    uint2 words = inOcclusion[uint(texel.y) * w + uint(texel.x)];
    return occlusion_unpack_share(share == OCCLUSION_SUN ? words.x : words.y, 0.0).light.x;
}

// SV_VulkanVertexID: SV_VertexID subtracts BaseVertex, which needs draw parameters a Raspberry Pi 5's v3dv lacks.
[shader("vertex")]
FullscreenVsOut lighting_vs_main(uint vid : SV_VulkanVertexID)
{
    return fullscreen_vs(vid);
}

[shader("fragment")]
float4 lighting_fs_main(FullscreenVsOut In) : SV_Target
{
    // The lighting pass covers the G-buffer's full extent, so SV_Position names the texel the geometry pass wrote.
    int3 texel = int3(int2(In.svPosition.xy), 0);
    float depth = inDepth.Load(texel).r;
    if (depth <= FAR_DEPTH) discard;

    float4 clipPos = float4(fullscreen_uv_to_ndc(In.uv), depth, 1.0);
    float4 worldPos = mul(globalUBO.inv_view, mul(globalUBO.inv_projection, clipPos));
    worldPos /= worldPos.w;

    GBufferTexels t;
    t.normalMetallic = inNormal.Load(texel);
    t.albedoOcclusion = inAlbedo.Load(texel);
    if (scene_debug_view(sceneUBO) != DEBUG_VIEW_OFF)
    {
        t.roughnessEmissive = inMaterial.Load(texel);
        t.dielectric = inDielectric.Load(texel);
        return float4(hdr_safe(scene_debug_color(sceneUBO, gbuffer_unpack(t, worldPos.xyz))), 1.0);
    }
    // KHR_materials_unlit: skip lighting, shadowing and emissive alike.
    if (gbuffer_unlit(t.normalMetallic))
        return float4(through_fog(sceneUBO, hdr_safe(t.albedoOcclusion.rgb), worldPos.xyz), 1.0);
    t.roughnessEmissive = inMaterial.Load(texel);
    t.dielectric = inDielectric.Load(texel);
    SurfacePoint s = gbuffer_unpack(t, worldPos.xyz);

    float3 L = normalize(-sceneUBO.dirLight.direction.xyz);
    float3 V = normalize(sceneUBO.cam_pos.xyz - s.position);
    float3 lightColor = sceneUBO.dirLight.color.rgb;
    float lightIntensity = sceneUBO.dirLight.color.w;

    float4 reflectance = surface_reflectance(s.albedo, s.metallic, s.dielectric);
    // The fit once per pixel, not once per light: the sun, every punctual light and the ambient share it.
    float2 energy = ggx_energy(dot(s.n, V), s.roughness);
    float3 sunDirect =
        brdf_direct(s.n, V, L, s.albedo, s.metallic, s.roughness, reflectance, lightColor * lightIntensity, energy);
    // The maps and the depth find the same casters, so the darker one counts.
    float shadowed;
    if (sceneUBO.sunDisk.y > 0.5)
        shadowed = traced_share(texel.xy, OCCLUSION_SUN);
    else
        shadowed = min(1.0 - calc_cascaded_shadow(s.position, s.n, L, sceneUBO),
                       scene_contact(sceneUBO, texel.xy, depth, false));
    // The clouds join the cascades inside surface_lighting's strength mix, as an opaque cloud is a cascade shadow.
    float sunVisibility = shadowed * scene_cloud_transmittance(sceneUBO, s.position);

    // The cascades shadow the sun only; the first point and spot lights have their own cubes.
    float3 punctual = punctual_lighting(s.position, s.n, V, s.albedo, s.metallic, s.roughness, reflectance, energy,
                                        s.layers, sceneUBO.punctualShadowCount, In.svPosition.xy,
                                        sceneUBO.lightTiles.xy);
    float skyOpen;
    if (sceneUBO.sunDisk.z > 0.5)
        skyOpen = screen_space_occlusion(traced_share(texel.xy, OCCLUSION_SKY), sceneUBO.screenOcclusion.x, false);
    else
        skyOpen = scene_screen_occlusion(sceneUBO, texel.xy, depth, false);
    // The sky lights what the sun cannot reach, as far as the surface's occlusion and SSAO let it.
    float3 ambient = sceneUBO.dirLight.direction.w * s.occlusion
                     * skyOpen
                     * scene_cloud_ambient(sceneUBO, s.position, s.n)
                     * scene_sky_ambient(sceneUBO, s.position, s.n, V, s.albedo, s.metallic, s.roughness, reflectance,
                                         energy, s.layers);

    // Emitted light is not shadowed.
    return float4(through_fog(sceneUBO, surface_lighting(sunDirect, sunVisibility,
                                                                  sceneUBO.cascadedShadowIntensity, punctual,
                                                                  ambient, s.emissive),
                              s.position),
                  1.0);
}