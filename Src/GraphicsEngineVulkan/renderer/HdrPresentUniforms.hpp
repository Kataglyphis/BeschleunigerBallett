// Host mirror of OxidANT's hdr_present.slang HdrPresentUniforms; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins it.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

struct HdrPresentUniforms
{
    // x: HdrShown's surfaceWhite.
    vec4 params;
};

}// namespace Kataglyphis::VulkanRendererInternals
