import scene_types;
import ambient_maps;
import material_fetch;
import material_rules;
import base_color;
import cascaded_shadow;
import cloud_shadow_map;
import gbuffer;
import push_constants;
import raster_geometry;
import material_textures;
import hdr_safe;
import layered_brdf;
import punctual_lights;
import scene_debug;
import scene_fog;
import scene_glass;
import screen_occlusion;
import specular_aa;
import surface_lighting;
import thin_film;
import transmission;
import vertex_pose;

// Defined by rasterizer_uniform_index.slang, the build for a device without non-uniform indexing.
#if defined(KATAGLYPHIS_UNIFORM_TEXTURE_INDEX)
export static const bool kUniformTextureIndex = true;
#else
export static const bool kUniformTextureIndex = false;
#endif
// Defined by rasterizer_draw_textures.slang, the build for a device that cannot index a texture array.
#if defined(KATAGLYPHIS_DRAW_TEXTURE_SET)
export static const bool kDrawTextureSet = true;
#else
export static const bool kDrawTextureSet = false;
#endif

[[vk::push_constant]] PushConstantRasterizer pc_raster;

[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[shader("vertex")]
RasterVsOut vs_main(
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

// An indirect call's draw has its record's number as first instance; SV_InstanceID would need draw parameters for it.
[shader("vertex")]
IndirectVsOut vs_indirect(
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

float4 shaded(RasterVsOut In, uint objectIndex, uint triangleIndex, bool isFrontFace)
{
    ObjectDescription obj = fetch_object_description(objectIndex);
    ObjMaterial material = fetch_material(obj, triangleIndex);

    float3 L = normalize(-sceneUBO.dirLight.direction.xyz);
    // Only doubleSided materials and an unsure winding disable culling (MeshDrawRecorder.cpp).
    float3 V = normalize(sceneUBO.cam_pos.xyz - In.worldPosition);
    isFrontFace = shows_front(isFrontFace, obj.winding == WINDING_UNSURE, In.shadingNormal, V);
    float mipBias = sceneUBO.screenOcclusion.w;
    float3 vertexNormal = normalize(In.shadingNormal);
    float3 N = resolved_normal(vertexNormal, In.worldTangent, isFrontFace, obj, material, In.texCoords, mipBias);
    // Before any discard, after which a neighbour may hold no normal to differ from.
    float3 normalAcross = ddx(N);
    float3 normalDown = ddy(N);
    // The coat lies on the vertex normal, whatever the normal map says of the surface below it.
    SurfaceLayers layers = material_layers(material.lobes, material.sheen, vertexNormal, In.worldTangent, isFrontFace);
    // One triangle has one material, so a pixel's neighbours take the same side and the derivatives stay defined.
    if (layers.coat > 0.0)
        layers.coat_roughness = roughness_over_pixel(layers.coat_roughness, ddx(layers.coat_normal), ddy(layers.coat_normal));

    // map_d alpha feeds both branches' material_masked_out(), so it is sampled once up front.
    float alphaTexSample = 1.0;
    if (material.alphaTextureID >= 0)
    {
        alphaTexSample = sample_alpha(obj, material, In.texCoords, mipBias);
    }

    float3 albedo;
    float sampledAlpha = In.fragmentColor.a * alphaTexSample;
    if (material.textureID >= 0)
    {
        float4 baseSample = sample_base_color(obj, material, In.texCoords, mipBias);
        sampledAlpha *= baseSample.a;
        albedo = base_color(material, baseSample.xyz);
    }
    else
    {
        albedo = material.diffuse;
    }
    if (material_masked_out(material, sampledAlpha)) discard;

    albedo *= In.fragmentColor.rgb;

    // The transparent pass blends BLEND materials by this; every other material covers its pixel.
    float coverage = blend_coverage(material, sampledAlpha);

    if (scene_debug_view(sceneUBO) != DEBUG_VIEW_OFF)
    {
        SurfacePoint shown;
        shown.position = In.worldPosition;
        shown.n = N;
        float2 factors = resolved_metallic_roughness(obj, material, In.texCoords, mipBias);
        shown.albedo = albedo;
        shown.metallic = factors.x;
        shown.roughness = roughness_over_pixel(factors.y, normalAcross, normalDown);
        shown.dielectric = material.dielectric;
        shown.occlusion = resolved_occlusion(obj, material, In.texCoords, mipBias);
        shown.emissive = resolved_emission(obj, material, In.texCoords, mipBias);
        shown.layers = no_layers();
        // Through the G-buffer's packing, so an unlit surface shows as the deferred path shows it.
        shown = gbuffer_unpack(gbuffer_pack(shown, material.unlit != 0), In.worldPosition);
        // A BLEND surface shows whole wherever it shows at all: a mix of two values would be neither's.
        return float4(hdr_safe(scene_debug_color(sceneUBO, shown)), coverage > 0.0 ? 1.0 : 0.0);
    }

    // KHR_materials_unlit: skip lighting, shadowing and emissive alike.
    if (material.unlit != 0) return float4(through_fog(sceneUBO, hdr_safe(albedo), In.worldPosition), coverage);

    float2 metallicRoughness = resolved_metallic_roughness(obj, material, In.texCoords, mipBias);
    float metallic = metallicRoughness.x;
    float roughness = roughness_over_pixel(metallicRoughness.y, normalAcross, normalDown);
    float3 lightColor = sceneUBO.dirLight.color.rgb;
    float lightIntensity = sceneUBO.dirLight.color.w;

    // The file's roughness: light that goes through a wall is not turned with its normals over the pixel.
    lay_glass(layers, float4(material.glass.xy, material.glass.z * In.worldScale, 0.0), material.absorption,
              metallicRoughness.y, isFrontFace);
    lay_film(layers, material.film);
    // The fit once per fragment, not once per light: the sun, every punctual light and the ambient share it.
    float2 energy = layers_toward(layers, N, V, roughness);
    float4 reflectance = reflectance_toward(layers, albedo, metallic, material.dielectric, N, V);
    bool transmissive = layers.transmission > 0.0;
    // Neither leaves the depth that the screen's occlusion was found by.
    bool seenThrough = transmissive || material.alphaMode == ALPHA_BLEND;
    // The side the sun lights: the far one of a surface its light goes through.
    float3 lit = goes_through(layers, N, L) ? -N : N;
    float3 sunDirect =
        layered_direct(N, V, L, albedo, metallic, roughness, reflectance, lightColor * lightIntensity, energy, layers);
    // The maps and the depth find the same casters, so the darker one counts.
    float shadowed = min(1.0 - calc_cascaded_shadow(In.worldPosition, lit, L, sceneUBO),
                         scene_contact(sceneUBO, int2(In.svPosition.xy), In.svPosition.z, seenThrough));
    // The clouds join the cascades inside surface_lighting's strength mix, as an opaque cloud is a cascade shadow.
    float sunVisibility = shadowed * scene_cloud_transmittance(sceneUBO, In.worldPosition);

    // The cascades shadow the sun only; the first point and spot lights have their own cubes.
    float3 punctual = punctual_lighting(In.worldPosition, N, V, albedo, metallic, roughness, reflectance, energy,
        layers, sceneUBO.punctualShadowCount, In.svPosition.xy, sceneUBO.lightTiles.xy);
    // The sky lights what the sun cannot reach, as far as the surface's occlusion and SSAO let it.
    float3 bent = N;
    // Such a device's stage has no image left for the way (MaterialPassBindings.hpp).
    if (!kDrawTextureSet)
        bent = scene_bent_normal(sceneUBO, globalUBO.inv_view, int2(In.svPosition.xy), In.svPosition.z, N, seenThrough);
    float3 ambient = sceneUBO.dirLight.direction.w * resolved_occlusion(obj, material, In.texCoords, mipBias)
                     * scene_screen_occlusion(sceneUBO, int2(In.svPosition.xy), In.svPosition.z, seenThrough)
                     * scene_cloud_ambient(sceneUBO, In.worldPosition, N)
                     * scene_sky_ambient(sceneUBO, In.worldPosition, N, V, albedo, metallic, roughness,
                                         reflectance, energy, layers, bent);

    // Emitted light is not shadowed, but the coat lies over it.
    float3 emitted = resolved_emission(obj, material, In.texCoords, mipBias) * coat_transmission(layers);
    float3 color = through_fog(sceneUBO, surface_lighting(sunDirect, sunVisibility, sceneUBO.cascadedShadowIntensity,
                                                          punctual, ambient, emitted),
                               In.worldPosition);
    if (transmissive)
    {
        SurfacePoint glass;
        glass.position = In.worldPosition;
        glass.n = N;
        glass.albedo = albedo;
        glass.metallic = metallic;
        glass.roughness = roughness;
        glass.dielectric = material.dielectric;
        glass.occlusion = 1.0;
        glass.emissive = float3(0.0);
        glass.layers = layers;
        color += scene_light_through(globalUBO, sceneUBO, glass, energy, In.svPosition);
    }
    return float4(hdr_safe(color), coverage);
}

// The wireframe's edges, over the faces either raster path shows in DEBUG_WIRE_FACE.
[shader("fragment")]
float4 fs_wire() : SV_Target
{
    return float4(hdr_safe(debug_code(DEBUG_WIRE_EDGE)), 1.0);
}

[shader("fragment")]
float4 fs_main(RasterVsOut In, uint primitiveID : SV_PrimitiveID, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    return shaded(In, pc_raster.objectIndex, pc_raster.firstTriangle + primitiveID, isFrontFace);
}

[shader("fragment")]
float4 fs_indirect(IndirectVsOut In, uint primitiveID : SV_PrimitiveID, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    return shaded(In.surface, In.objectIndex, In.firstTriangle + primitiveID, isFrontFace);
}

void discard_masked_out(RasterVsOut In, uint objectIndex, uint triangleIndex)
{
    ObjectDescription obj = fetch_object_description(objectIndex);
    ObjMaterial material = fetch_material(obj, triangleIndex);
    float mipBias = sceneUBO.screenOcclusion.w;
    float sampledAlpha = In.fragmentColor.a;
    if (material.alphaTextureID >= 0)
        sampledAlpha *= sample_alpha(obj, material, In.texCoords, mipBias);
    if (material.textureID >= 0)
        sampledAlpha *= sample_base_color(obj, material, In.texCoords, mipBias).a;
    if (material_masked_out(material, sampledAlpha)) discard;
}

// SSAO's depth on the forward path, drawn before fs_main shades: the opaque and MASK fragments it keeps.
[shader("fragment")]
void fs_depth_prepass(RasterVsOut In, uint primitiveID : SV_PrimitiveID)
{
    discard_masked_out(In, pc_raster.objectIndex, pc_raster.firstTriangle + primitiveID);
}

[shader("fragment")]
void fs_depth_prepass_indirect(IndirectVsOut In, uint primitiveID : SV_PrimitiveID)
{
    discard_masked_out(In.surface, In.objectIndex, In.firstTriangle + primitiveID);
}
