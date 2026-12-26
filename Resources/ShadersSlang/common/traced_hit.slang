import scene_types;
import base_color;
import material_fetch;
import material_rules;
import material_textures;
import gltf_material;
import path_integrator;
import ray_cone;
import ray_traversal;
import surface_lighting;
import thin_film;
import transmission;
import vertex_pose;

// The C++ ray-traced hit as both the ray-traced mode and path_tracing.slang shade it, whichever way its ray was traced.

// A hit's surface as a ray along `rayDirection` meets it, its textures read as wide as `cone` is there.
TracedSurface traced_surface(RayHit hit, float3 rayDirection, RayCone cone)
{
    ObjectDescription obj = fetch_object_description(hit.object);
    uint primitiveID = hit.primitive;
    float2 bary = hit.barycentrics;
    float3x4 objToWorld = hit.object_to_world;
    float3x4 worldToObject = hit.world_to_object;
    bool frontFace = hit.front_face;
    // The trace told the side by the posed vertices' winding, which a mirroring pose turns over; raster flips its state.
    frontFace = frontFace != (obj.winding == WINDING_REVERSED);
    Vertices* vertices = obj.vertex_address;
    Indices* indices = obj.index_address;

    int3 tri = indices->i[primitiveID];
    Vertex v0 = vertices->v[tri.x];
    Vertex v1 = vertices->v[tri.y];
    Vertex v2 = vertices->v[tri.z];

    float3 barycentrics = float3(1.0 - bary.x - bary.y, bary.x, bary.y);

    float3 objectPos = v0.position * barycentrics.x + v1.position * barycentrics.y + v2.position * barycentrics.z;
    // float3x4 is 3 rows × 4 cols; mul(float3x4, float4) = float3.
    float3 hitWorldPosition = mul(objToWorld, float4(objectPos, 1.0));

    // Inverse-transpose = row-multiply worldToObject: mul(v, M), not mul(M, v). Unit length first, as raster has them.
    float3 n0 = normalize_or(mul(v0.normal, (float3x3)worldToObject), float3(0.0));
    float3 n1 = normalize_or(mul(v1.normal, (float3x3)worldToObject), float3(0.0));
    float3 n2 = normalize_or(mul(v2.normal, (float3x3)worldToObject), float3(0.0));
    float3 authoredNormal = normalize(n0 * barycentrics.x + n1 * barycentrics.y + n2 * barycentrics.z);
    frontFace = shows_front(frontFace, obj.winding == WINDING_UNSURE, authoredNormal, -rayDirection);
    // The winding decides the side, as SV_IsFrontFace does in raster; near a silhouette the vertex normal can disagree.
    float3 hitWorldNormal = frontFace ? authoredNormal : -authoredNormal;
    // The triangle's own plane, facing the ray: what the next ray must leave from and stay above.
    float3 triangleNormal = mul(cross(v1.position - v0.position, v2.position - v0.position), (float3x3)worldToObject);
    float3 faceNormal = dot(triangleNormal, triangleNormal) > 1e-30 ? normalize(triangleNormal) : hitWorldNormal;
    faceNormal = dot(faceNormal, rayDirection) <= 0.0 ? faceNormal : -faceNormal;

    float4 firstUv = uv_sets(v0.texture_coords, v0.texture_coords1);
    float4 uvEdge1 = uv_sets(v1.texture_coords, v1.texture_coords1) - firstUv;
    float4 uvEdge2 = uv_sets(v2.texture_coords, v2.texture_coords1) - firstUv;
    float4 texCoords = firstUv + uvEdge1 * barycentrics.y + uvEdge2 * barycentrics.z;
    UvFootprint reach = cone_footprint(cone, hit.distance, rayDirection,
        mul(objToWorld, float4(v1.position - v0.position, 0.0)), mul(objToWorld, float4(v2.position - v0.position, 0.0)),
        uvEdge1, uvEdge2);

    ObjMaterial material = fetch_material(obj, primitiveID);

    // Only a normal map and a stretched highlight have a direction along the surface.
    float4 worldTangent = float4(0.0);
    if (material.normalTextureID >= 0 || material.lobes.z > 0.0)
    {
        // A tangent is a surface direction: objToWorld, not the inverse-transpose.
        float3 t0 = normalize_or(mul(objToWorld, float4(v0.tangent.xyz, 0.0)), float3(0.0));
        float3 t1 = normalize_or(mul(objToWorld, float4(v1.tangent.xyz, 0.0)), float3(0.0));
        float3 t2 = normalize_or(mul(objToWorld, float4(v2.tangent.xyz, 0.0)), float3(0.0));
        float3 along = normalize_or(t0 * barycentrics.x + t1 * barycentrics.y + t2 * barycentrics.z, float3(0.0));
        float tangentSign = v0.tangent.w * barycentrics.x + v1.tangent.w * barycentrics.y + v2.tangent.w * barycentrics.z;
        worldTangent = float4(along, tangentSign * mirror_sign((float3x3)objToWorld));
    }
    // The mapped normal shades as raster's does; the triangle's face normal offsets the next ray and bounds it.
    float3 shadingNormal = hitWorldNormal;
    if (material.normalTextureID >= 0)
        shadingNormal = resolved_normal_over(authoredNormal, worldTangent, frontFace, obj, material, texCoords, reach);

    float4 vertexColor = v0.color * barycentrics.x + v1.color * barycentrics.y + v2.color * barycentrics.z;
    float alpha = vertexColor.a;
    float3 albedo;
    if (material.textureID >= 0)
    {
        float4 sampled = sample_base_color_over(obj, material, texCoords, reach);
        alpha *= sampled.a;
        albedo = base_color(material, sampled.rgb);
    }
    else
    {
        albedo = material.diffuse;
    }
    albedo *= vertexColor.rgb;

    // Factor times texture, as raster reads them.
    float2 metallicRoughness = resolved_metallic_roughness_over(obj, material, texCoords, reach);

    TracedSurface s;
    s.position = hitWorldPosition;
    s.face_normal = faceNormal;
    s.normal = shadingNormal;
    s.albedo = albedo;
    s.emissive = resolved_emission_over(obj, material, texCoords, reach);
    // The path tracer's to fill, as only it draws the surfaces that glow.
    s.emitter_density = 0.0;
    s.metallic = metallicRoughness.x;
    s.roughness = metallicRoughness.y;
    s.dielectric = material.dielectric;
    s.occlusion = resolved_occlusion_over(obj, material, texCoords, reach);
    // An opacity map makes its material a MASK one, so no blended surface has one to read.
    s.coverage = blend_coverage(material, alpha);
    // KHR_materials_unlit ends shading at its albedo, before metallic can darken it.
    s.unlit = material.unlit != 0;
    s.layers = material_layers(material.lobes, material.sheen, authoredNormal, worldTangent, frontFace);
    lay_glass(s.layers, material.glass, material.absorption, s.roughness, frontFace);
    lay_film(s.layers, material.film);
    return s;
}

// What the way to a light leads through, whoever traces it, for path_integrator's light_left.
struct SceneShadows<R : IRayTraversal> : IShadowScene
{
    R rays;

    uint blocker(TracedSegment segment, bool any_hit, out TracedSurface s)
    {
        RayHit hit;
        s = no_surface();
        if (!rays.meets(segment, any_hit, hit))
            return BLOCKED_BY_NOTHING;
        ObjMaterial material = fetch_material(fetch_object_description(hit.object), hit.primitive);
        // A blended surface keeps its whole shadow, whatever else it is, and an unlit one shows its colour alone.
        if (material.glass.x <= 0.0 || material.alphaMode == ALPHA_BLEND || material.unlit != 0)
            return BLOCKED_BY_SOLID;
        if (!any_hit)
            s = traced_surface(hit, segment.direction, segment.cone);
        return BLOCKED_BY_GLASS;
    }
};
