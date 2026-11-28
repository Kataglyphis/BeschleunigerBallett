#pragma once

#include <vulkan/vulkan.hpp>

import kataglyphis.vulkan.buffer;
namespace Kataglyphis::VulkanRendererInternals {
struct TopLevelAccelerationStructure
{
    vk::AccelerationStructureKHR vulkanAS;
    VulkanBuffer vulkanBuffer;
    // Kept for an update, which rewrites the instances in place and needs its own scratch.
    VulkanBuffer instanceBuffer;
    VulkanBuffer updateScratchBuffer;
};
}// namespace Kataglyphis::VulkanRendererInternals