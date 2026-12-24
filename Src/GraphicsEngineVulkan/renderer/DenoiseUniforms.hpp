// OxidANT's denoise_passes.slang's DenoiseFrame; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

struct DenoiseUniforms
{
    // Width, height, the samples in the mean, how far apart the pass reads its neighbours.
    uvec4 size;
    mat4 clip_to_world;
    // The view the last pictures were drawn from.
    mat4 last_world_to_clip;
    mat4 last_clip_to_world;
    // x: 1 when the last pictures show the same scene under the same light.
    uvec4 last;
};

}// namespace Kataglyphis::VulkanRendererInternals
