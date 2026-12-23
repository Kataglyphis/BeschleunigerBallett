#pragma once
#include <vulkan/vulkan.hpp>

import kataglyphis.vulkan.buffer;

namespace Kataglyphis::VulkanRendererInternals {
struct BottomLevelAccelerationStructure
{
    vk::AccelerationStructureKHR vulkanAS;
    VulkanBuffer vulkanBuffer;
    // Only for the meshes a clip moves, whose BLAS each traced pose updates in place.
    VulkanBuffer updateScratchBuffer;
};
}// namespace Kataglyphis::VulkanRendererInternals