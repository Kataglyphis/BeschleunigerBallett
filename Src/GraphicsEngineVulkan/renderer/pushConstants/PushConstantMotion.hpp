// Host mirror of moved_mesh.slang's push constants; SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

// The 128 bytes every Vulkan device has room for.
struct PushConstantMotion
{
    mat4 model;
    mat4 last_model;
};

}// namespace Kataglyphis::VulkanRendererInternals
