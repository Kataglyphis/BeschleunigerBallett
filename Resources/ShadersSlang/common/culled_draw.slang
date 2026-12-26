import mesh_instances;

// A mesh at one place of an indirect draw, which cannot push constants of its own; hand-mirrored by CullUniforms.hpp.
struct CulledDraw
{
    // The model matrix's columns, as no packing rule turns an array of vectors round.
    float4 model[4];
    // Its box in the world; an inverted one is unknown.
    float3 box_min;
    uint index_count;
    float3 box_max;
    uint first_index;
    int vertex_offset;
    // Its object_description entry.
    uint object_index;
    // The indirect call it belongs to and its place in there.
    uint run;
    uint slot;
    // The place's rows, which only a mesh with places has: then `placed` is 1.
    InstanceRows* place;
    uint placed;
    // As push_constants.slang's firstTriangle, for the level of detail that index_count and first_index name.
    uint first_triangle;
};
