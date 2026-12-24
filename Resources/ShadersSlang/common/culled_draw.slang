import push_constants;

// One mesh of an indirect draw, which cannot push constants of its own; hand-mirrored by CullUniforms.hpp.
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
};

// What the draw's own push constants would have been; `draws` is the address of the records.
PushConstantRasterizer culled_draw_constants(PushConstantRasterizer pc, uint index)
{
    CulledDraw draw = ((CulledDraw*)pc.draws)[index];
    PushConstantRasterizer own;
    own.model = transpose(float4x4(draw.model[0], draw.model[1], draw.model[2], draw.model[3]));
    own.objectIndex = draw.object_index;
    own.draws = pc.draws;
    return own;
}
