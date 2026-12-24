import culled_draw;

// Hand-mirrored by PushConstantRasterizer.hpp; the vertex stage derives the normal transform from model.
struct PushConstantRasterizer
{
    float4x4 model;
    uint objectIndex;
    // An indirect call's records, which hold the two above instead; null for a draw of its own.
    CulledDraw* draws;
};
