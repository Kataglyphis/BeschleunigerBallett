// taa.slang's TemporalUniforms; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

struct TemporalUniforms
{
    // From this frame's clip space, without its jitter, to the last frame's.
    mat4 reprojection;
    // xy: the jitter in NDC, z: the depth of a point infinitely far away, w: unused.
    vec4 view;
    // x: the most frames a pixel's mean spans (0: no history), y: 1 while the picture stands still, z: 1 with motion.
    vec4 mean;
};

}// namespace Kataglyphis::VulkanRendererInternals
