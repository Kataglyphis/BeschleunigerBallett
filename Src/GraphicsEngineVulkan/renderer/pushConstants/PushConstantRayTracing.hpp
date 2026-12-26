// Host mirrors of the ray-tracing push constants; SharedStructOffsetsMatchTheCompiledSpirv pins their layouts.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
#include <cstdint>
namespace Kataglyphis::VulkanRendererInternals {

// drawn_sky.slang's mode and the photo sky's yaw about up, for a camera ray that ends in the sky behind glass.
struct RayTracedSky
{
    float mode;
    float yaw;
};

struct PushConstantRaytracing
{
    vec4 clear_color;
    float sky_mode;
    float skybox_yaw;
};

// ray_traced_bvh.slang's: the frame, and the dispatch's tile of it in pixels.
struct PushConstantRaytracingBvh
{
    uint32_t width;
    uint32_t height;
    uint32_t tile_x;
    uint32_t tile_y;
    uint32_t tile_width;
    uint32_t tile_height;
    float sky_mode;
    float skybox_yaw;
};

}// namespace Kataglyphis::VulkanRendererInternals
