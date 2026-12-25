import scene_types;
import base_color;
import material_fetch;
import material_rules;
import material_textures;

// glTF MASK alpha test shared by raytrace.rahit.slang, bvh_rays.slang and the ray queries, which have no any-hit stage.

// True when the hit is a MASK material whose alpha falls below its cutoff; OPAQUE and BLEND never are.
bool ray_hit_masked_out(ObjectDescription obj, uint primitiveID, float2 bary)
{
    ObjMaterial material = fetch_material(obj, primitiveID);

    if (material.alphaMode != ALPHA_MASK) { return false; }

    Vertices* vertices = obj.vertex_address;
    Indices* indices = obj.index_address;
    int3 ind = indices->i[primitiveID];

    float3 barycentrics = float3(1.0 - bary.x - bary.y, bary.x, bary.y);

    float vertexAlpha = vertices->v[ind.x].color.a * barycentrics.x
                       + vertices->v[ind.y].color.a * barycentrics.y
                       + vertices->v[ind.z].color.a * barycentrics.z;

    float sampledAlpha = vertexAlpha;
    if (material.textureID >= 0 || material.alphaTextureID >= 0)
    {
        float4 texCoords = uv_sets(vertices->v[ind.x].texture_coords, vertices->v[ind.x].texture_coords1) * barycentrics.x
                         + uv_sets(vertices->v[ind.y].texture_coords, vertices->v[ind.y].texture_coords1) * barycentrics.y
                         + uv_sets(vertices->v[ind.z].texture_coords, vertices->v[ind.z].texture_coords1) * barycentrics.z;
        // Explicit LOD: ray queries have no derivatives, so an implicit-LOD .Sample() fails SPIR-V validation.
        if (material.textureID >= 0)
        {
            int textureId = resolve_texture_slot(obj, material);
            sampledAlpha *= textures[material_texture_index(textureId)].SampleLevel(textureSamplers[material_texture_index(textureId)], base_color_uv(texCoords, material), 0.0).a;
        }
        if (material.alphaTextureID >= 0)
        {
            sampledAlpha *= sample_alpha_lod0(obj, material, texCoords);
        }
    }

    return material_masked_out(material, sampledAlpha);
}

// Commits every candidate a MASK cut-out keeps: with no any-hit stage, a ray query alpha-tests its candidates here.
void commit_unmasked_candidates(inout RayQuery<0> query)
{
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            uint candidateObjIndex = query.CandidateInstanceID() + query.CandidateGeometryIndex();
            ObjectDescription candidateObj = fetch_object_description(candidateObjIndex);
            if (!ray_hit_masked_out(candidateObj, query.CandidatePrimitiveIndex(),
                query.CandidateTriangleBarycentrics()))
            {
                query.CommitNonOpaqueTriangleHit();
            }
        }
    }
}
