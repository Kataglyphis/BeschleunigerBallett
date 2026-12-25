// OxidANT's traced_occlusion.slang's OcclusionFrame; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
#include "renderer/DenoiseUniforms.hpp"
namespace Kataglyphis::VulkanRendererInternals {

struct TracedOcclusionUniforms
{
    // size.z holds the rays a pixel casts. The views are without temporal anti-aliasing's jitter.
    DenoiseUniforms view;
    // Towards the sun, and the tangent of its angular radius, below 0 without traced shadows.
    vec4 sun;
    // x: how far an occluder still hides the sky, 0 without traced occlusion, y: the depth infinitely far away.
    vec4 sky;
    // x: the number of the frame's first ray, y: how many frames ago the scene or the sun changed.
    uvec4 drawn;
};

}// namespace Kataglyphis::VulkanRendererInternals
