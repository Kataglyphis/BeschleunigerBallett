import box_cull;
import culled_draw;

// Which GPU-driven draws run: first what the last frame showed, then what the depth pyramid of those does not hide.

// Hand-mirrored by CullUniforms.hpp.
struct CullFrame
{
    float4x4 view_proj;
    // Inward and normalised; six zero planes cull nothing.
    float4 planes[6];
    uint2 depth_size;
    uint levels;
    uint draw_count;
};

// VkDrawIndexedIndirectCommand.
struct DrawArguments
{
    uint index_count;
    uint instance_count;
    uint first_index;
    int vertex_offset;
    uint first_instance;
};

[vk::binding(0, 0)] ConstantBuffer<CullFrame> frame;
[vk::binding(1, 0)] StructuredBuffer<CulledDraw> draws;
// One word a draw: whether the last frame's late_main saw it.
[vk::binding(2, 0)] RWStructuredBuffer<uint> shown;
// Three lists of every draw: the early ones, the late ones, and both.
[vk::binding(3, 0)] RWStructuredBuffer<DrawArguments> arguments;
// For each run, how far each list's part of it has to be read; zeroed before.
[vk::binding(4, 0)] RWStructuredBuffer<uint> counts;
// The draws in the frustum, those of them that run and the triangles of these; zeroed before.
[vk::binding(5, 0)] RWStructuredBuffer<uint> tally;
[vk::binding(6, 0)] Texture2D<float> pyramid;

static const uint LIST_EARLY = 0u;
static const uint LIST_LATE = 1u;
static const uint LIST_ALL = 2u;
static const uint LISTS = 3u;

bool in_frustum(CulledDraw draw)
{
    if (!box_known(draw.box_min, draw.box_max)) return true;
    for (uint i = 0u; i < 6u; ++i)
    {
        if (box_outside_plane(frame.planes[i], draw.box_min, draw.box_max)) return false;
    }
    return true;
}

bool hidden(CulledDraw draw)
{
    HiZFootprint footprint = hi_z_footprint(frame.view_proj, draw.box_min, draw.box_max, frame.depth_size);
    uint level = hi_z_level(footprint, frame.levels);
    int2 lo = int2(hi_z_texel(footprint.lo, frame.depth_size, level));
    int2 hi = int2(hi_z_texel(footprint.hi, frame.depth_size, level));
    int mip = int(level);
    float4 farthest = float4(pyramid.Load(int3(lo, mip)), pyramid.Load(int3(hi.x, lo.y, mip)),
                             pyramid.Load(int3(lo.x, hi.y, mip)), pyramid.Load(int3(hi, mip)));
    return hi_z_hides(footprint, farthest);
}

// A draw that does not run keeps its place with no instance: ties go to the last draw, so the order must stay.
void list_draw(uint list, uint index, CulledDraw draw, bool runs)
{
    DrawArguments own;
    own.index_count = draw.index_count;
    own.instance_count = runs ? 1u : 0u;
    own.first_index = draw.first_index;
    own.vertex_offset = draw.vertex_offset;
    own.first_instance = index;
    arguments[list * frame.draw_count + index] = own;
    if (runs) InterlockedMax(counts[draw.run * LISTS + list], draw.slot + 1u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void early_main(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x;
    if (index >= frame.draw_count) return;
    CulledDraw draw = draws[index];
    list_draw(LIST_EARLY, index, draw, shown[index] != 0u && in_frustum(draw));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void late_main(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x;
    if (index >= frame.draw_count) return;
    CulledDraw draw = draws[index];
    bool considered = in_frustum(draw);
    bool early = considered && shown[index] != 0u;
    bool now = considered && !hidden(draw);
    shown[index] = now ? 1u : 0u;
    list_draw(LIST_LATE, index, draw, now && !early);
    // An early draw that turned out hidden has left its depth behind, so a pass over that depth draws it too.
    list_draw(LIST_ALL, index, draw, now || early);
    if (considered) InterlockedAdd(tally[0], 1u);
    if (now || early)
    {
        InterlockedAdd(tally[1], 1u);
        InterlockedAdd(tally[2], draw.index_count / 3u);
    }
}
