// Hand-mirrored by PushConstantRasterizer.hpp; the vertex stage derives the normal transform from model.
struct PushConstantRasterizer
{
    float4x4 model;
    uint objectIndex;
    // The address of an indirect call's CulledDraw records, which hold the two above instead; 0 for a draw of its own.
    uint64_t draws;
};
