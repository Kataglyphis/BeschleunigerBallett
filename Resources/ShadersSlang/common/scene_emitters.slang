import scene_types;
import alpha_test;
import emitters;
import material_fetch;
import path_integrator;
import ray_traversal;
import shared_constants;
import traced_hit;

// The engine's glowing triangles as OxidANT's emitters.slang draws them, from the buffers SceneEmitters.cpp keeps.

// A place of a glowing mesh: kataglyphis_assets::emitter_table's record.
struct EmitterPlace
{
    EmitterCell cell;
    float4 object_to_world[3];
    float4 world_to_object[3];
    // The ObjectDescription's index.
    uint object;
    // RayHit's, which tells the places of a shared mesh apart.
    uint place;
    uint unused[2];
};

[vk::binding(EMITTER_PLACES_BINDING, 1)] StructuredBuffer<EmitterPlace> emitterPlaces;
[vk::binding(EMITTER_OBJECTS_BINDING, 1)] StructuredBuffer<uint> emitterObjects;
[vk::binding(EMITTER_CELLS_BINDING, 1)] StructuredBuffer<EmitterCell> emitterCells;

// The place that a ray met, or one past the table for a mesh that is never drawn.
uint emitter_place_of(RayHit hit)
{
    return emitterObjects[hit.object] + hit.place;
}

EmitterCorners scene_emitter_corners(uint instance, uint triangle)
{
    EmitterPlace at = emitterPlaces[instance];
    ObjectDescription obj = fetch_object_description(at.object);
    Vertices* vertices = obj.vertex_address;
    Indices* indices = obj.index_address;
    int3 tri = indices->i[triangle];
    float3x4 to_world = float3x4(at.object_to_world[0], at.object_to_world[1], at.object_to_world[2]);
    EmitterCorners corners;
    corners.a = mul(to_world, float4(vertices->v[tri.x].position, 1.0));
    corners.b = mul(to_world, float4(vertices->v[tri.y].position, 1.0));
    corners.c = mul(to_world, float4(vertices->v[tri.z].position, 1.0));
    return corners;
}

// The drawn point as a ray along `segment` would find it, dark where that ray would pass the triangle.
TracedSurface scene_emitter_surface(TracedSegment segment, EmitterPoint drawn)
{
    EmitterPlace at = emitterPlaces[drawn.instance];
    RayHit hit;
    hit.object = at.object;
    hit.place = at.place;
    hit.primitive = drawn.triangle;
    hit.barycentrics = drawn.barycentrics;
    hit.distance = segment.tmax;
    hit.object_to_world = float3x4(at.object_to_world[0], at.object_to_world[1], at.object_to_world[2]);
    hit.world_to_object = float3x4(at.world_to_object[0], at.world_to_object[1], at.world_to_object[2]);
    // A mirrored place turns the world's winding, not its mesh's.
    bool mirrored = determinant((float3x3)hit.object_to_world) < 0.0;
    hit.front_face = (dot(drawn.normal, segment.direction) < 0.0) != mirrored;
    TracedSurface s = traced_surface(hit, segment.direction, segment.cone);
    AlphaCandidate candidate = { hit.object, hit.primitive, hit.barycentrics, hit.front_face, hit.place };
    if (alpha_lets_through(candidate, segment.blends))
        s.emissive = float3(0.0);
    return s;
}
