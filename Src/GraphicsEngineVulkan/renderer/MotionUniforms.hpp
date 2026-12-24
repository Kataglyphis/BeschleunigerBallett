// motion_picture.slang's MotionFrame; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

// temporal.slang's TEMPORAL_UNMOVED: what the picture is cleared to, where the camera alone moved the surface.
inline constexpr float kUnmoved = 64.0F;

struct MotionUniforms
{
    // This frame's, with its jitter.
    mat4 view_proj;
    // The last resolved one's, without.
    mat4 last_view_proj;
    // xy: this frame's, in NDC; zw: unused.
    vec4 jitter;
};

}// namespace Kataglyphis::VulkanRendererInternals
