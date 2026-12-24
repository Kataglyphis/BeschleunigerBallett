// Host mirror of the pose push constants; SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include <cstdint>
namespace Kataglyphis::VulkanRendererInternals {

// One dispatch over one mesh; every address starts at the mesh's own first element.
struct PushConstantPose
{
    uint64_t rig_vertices;
    uint64_t rig_deltas;
    uint64_t matrices;
    uint64_t weights;
    uint64_t vertices;
    // Where the pose before this one is kept, three floats a vertex.
    uint64_t last_positions;
    uint32_t vertex_count;
    uint32_t weight_count;
    // This dispatch's first vertex: a mesh past one dispatch's reach takes several (PoseDispatch.hpp).
    uint32_t first_vertex;
};

}// namespace Kataglyphis::VulkanRendererInternals
