import scene_types;
import base_color;
import blend_chance;
import material_fetch;
import material_rules;
import material_textures;
import path_estimator;

// Which triangles a ray passes by their alpha, for raytrace.rahit.slang, bvh_rays.slang and the queries' own loop.

// A triangle a traversal came to, before it counts as a hit.
struct AlphaCandidate
{
    // The ObjectDescription's index.
    uint object;
    uint primitive;
    float2 barycentrics;
    // By the winding in the mesh's own space, as RayHit has it.
    bool front_face;
    // The instance, which tells the places of a shared mesh apart; 0 where nothing is left to chance.
    uint place;
};

// Whether raster culls the blended triangle, which shows the ray a back that its material does not have.
bool blend_faces_away(ObjectDescription obj, bool front_face)
{
    bool front = front_face != (obj.winding == WINDING_REVERSED);
    return obj.double_sided == 0u && obj.winding != WINDING_UNSURE && !front;
}

// Whether a ray passes the triangle: a MASK one below its cutoff, a BLEND one as `blends`, blend_chance's choice, says.
bool alpha_lets_through(AlphaCandidate at, uint blends)
{
    ObjectDescription obj = fetch_object_description(at.object);
    ObjMaterial material = fetch_material(obj, at.primitive);

    bool blended = material.alphaMode == ALPHA_BLEND && blends != MEETS_EVERY_BLEND;
    if (material.alphaMode != ALPHA_MASK && !blended) { return false; }
    // A closed glass with one side would cover twice.
    if (blended && blend_faces_away(obj, at.front_face)) { return true; }

    Vertices* vertices = obj.vertex_address;
    Indices* indices = obj.index_address;
    int3 ind = indices->i[at.primitive];

    float3 barycentrics = float3(1.0 - at.barycentrics.x - at.barycentrics.y, at.barycentrics.x, at.barycentrics.y);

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

    if (!blended) { return material_masked_out(material, sampledAlpha); }
    // One draw for each place, or a ray that passed one pane would pass its twins too.
    uint mesh = obj.many_places != 0u ? at.object ^ mix_bits(at.place + 1u) : at.object;
    return passes_blend(blends, mesh, at.primitive, blend_coverage(material, sampledAlpha));
}

// Commits every candidate the ray meets: with no any-hit stage, a ray query alpha-tests its candidates here.
void commit_unmasked_candidates(inout RayQuery<0> query, uint blends)
{
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            AlphaCandidate candidate;
            candidate.object = query.CandidateInstanceID() + query.CandidateGeometryIndex();
            candidate.primitive = query.CandidatePrimitiveIndex();
            candidate.barycentrics = query.CandidateTriangleBarycentrics();
            candidate.front_face = query.CandidateTriangleFrontFace();
            candidate.place = query.CandidateInstanceIndex();
            if (!alpha_lets_through(candidate, blends))
            {
                query.CommitNonOpaqueTriangleHit();
            }
        }
    }
}
