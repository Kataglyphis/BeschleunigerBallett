// Host mirrors of the ray-tracing push constants; SharedStructOffsetsMatchTheCompiledSpirv pins their layouts.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
#include <cstdint>
namespace Kataglyphis::VulkanRendererInternals {

struct PushConstantRaytracing
{ vec4 clear_color; };

// ray_traced_bvh.slang's: the frame, and the dispatch's tile of it in pixels.
struct PushConstantRaytracingBvh
{
    uint32_t width;
    uint32_t height;
    uint32_t tile_x;
    uint32_t tile_y;
    uint32_t tile_width;
    uint32_t tile_height;
};

}// namespace Kataglyphis::VulkanRendererInternals
