import culled_draw;
import mesh_instances;

// Hand-mirrored by PushConstantRasterizer.hpp; the vertex stage derives the normal transform from model.
struct PushConstantRasterizer
{
    float4x4 model;
    uint objectIndex;
    uint instanced; // 0 for a mesh drawn once, whose vertices lie in the model's space
    InstanceRows* instances; // the draw's first place
    // An indirect call's records, which hold the model and the index instead; null for a draw of its own.
    CulledDraw* draws;
};
