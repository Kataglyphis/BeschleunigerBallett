#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

namespace Kataglyphis {

// `properties` are required; memory a tile-based GPU backs only on demand is a wish, as desktop GPUs offer none.
inline VmaAllocationCreateInfo imageAllocationInfo(vk::ImageUsageFlags usage, vk::MemoryPropertyFlags properties)
{
    VmaAllocationCreateInfo info{};
    info.usage = VMA_MEMORY_USAGE_AUTO;
    info.requiredFlags = static_cast<VkMemoryPropertyFlags>(properties);
    if (usage & vk::ImageUsageFlagBits::eTransientAttachment) {
        info.preferredFlags = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
        info.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }
    return info;
}

}// namespace Kataglyphis
