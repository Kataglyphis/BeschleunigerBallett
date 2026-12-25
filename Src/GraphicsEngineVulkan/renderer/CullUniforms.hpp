// What the occlusion culling shares with culling/*.slang; SharedStructOffsetsMatchTheCompiledSpirv pins the layouts.
#pragma once
#include <array>
#include <cstdint>

#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

// hi_z_build.slang's numthreads, in x and in y.
inline constexpr uint32_t kHiZWorkgroupEdge = 8;
// occlusion_cull.slang's numthreads.
inline constexpr uint32_t kCullWorkgroupSize = 64;

// hi_z_build.slang's push constants.
struct PushConstantHiZ
{
    glm::uvec2 size;
    glm::uvec2 source_size;
};

// culled_draw.slang's record of a mesh at one place, which the cull tests and the draw's vertex stage read.
struct CulledDraw
{
    mat4 model;
    // The mesh's box in the world; an inverted one is unknown and never culled.
    vec3 box_min;
    uint index_count;
    vec3 box_max;
    uint first_index;
    int32_t vertex_offset;
    uint object_index;
    // The indirect call it belongs to and its place in there.
    uint run;
    uint slot;
    // The device address of its place's rows (MeshInstances.hpp), and whether it has one.
    uint64_t place;
    uint placed;
    // PushConstantRasterizer's firstTriangle, for the level of detail index_count and first_index name.
    uint first_triangle;
};

// occlusion_cull.slang's view of one frame.
struct CullFrame
{
    mat4 view_proj;
    std::array<vec4, 6> planes;
    glm::uvec2 depth_size;
    uint levels;
    uint draw_count;
};

// occlusion_cull.slang's lists: the draws the last frame showed, those its depth did not hide besides, and both.
enum class DrawList : uint32_t { Early, Late, All };
inline constexpr uint32_t kDrawLists = 3;

// occlusion_cull.slang's tally of the last late_main.
struct CullCounts
{
    // The GPU-driven draws in the frustum, and those of them that ran.
    uint32_t considered = 0;
    uint32_t drawn = 0;
    // Of the draws that ran.
    uint32_t triangles = 0;
};

}// namespace Kataglyphis::VulkanRendererInternals
