#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// A plain header, not a module, so the CPU suites and buildIntegrityTracingSuite.cpp read it without the engine.
namespace Kataglyphis {

// pose_vertices.slang's numthreads.
inline constexpr uint32_t kPoseWorkgroupSize = 64;
// The groups along one axis every Vulkan device takes in one dispatch (maxComputeWorkGroupCount's minimum).
inline constexpr uint32_t kPoseDispatchGroups = 65535;
inline constexpr uint32_t kPoseDispatchVertices = kPoseWorkgroupSize * kPoseDispatchGroups;

struct PoseDispatch
{
    uint32_t first_vertex = 0;
    uint32_t groups = 0;
};

// One mesh's dispatches, which pose each of its vertices once.
inline auto planPoseDispatches(uint32_t vertex_count) -> std::vector<PoseDispatch>
{
    std::vector<PoseDispatch> dispatches;
    // 64 bits, so stepping past the last vertex cannot wrap round to the first.
    for (uint64_t first = 0; first < vertex_count; first += kPoseDispatchVertices) {
        const uint64_t vertices = std::min<uint64_t>(vertex_count - first, kPoseDispatchVertices);
        dispatches.push_back(PoseDispatch{ .first_vertex = static_cast<uint32_t>(first),
          .groups = static_cast<uint32_t>((vertices + kPoseWorkgroupSize - 1U) / kPoseWorkgroupSize) });
    }
    return dispatches;
}

}// namespace Kataglyphis
