// Host mirror of the post push constants; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

struct PushConstantPost
{
    uint clouds_enabled;
    float bloom_strength;
    uint scene_scaled;
    uint tonemapper;
    uint dither;
    uint table_size;
    float table_strength;
    float peak;
};

}// namespace Kataglyphis::VulkanRendererInternals
