#include <gtest/gtest.h>

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

#include "vulkan_base/ImageAllocation.hpp"

using Kataglyphis::imageAllocationInfo;

// Required, lazily allocated memory would fail every image on a desktop GPU, which lists none.
TEST(ImageAllocationUnit, ATransientImagePrefersLazyMemoryAndNeverRequiresIt)
{
    const VmaAllocationCreateInfo info =
      imageAllocationInfo(vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransientAttachment,
        vk::MemoryPropertyFlagBits::eDeviceLocal);
    EXPECT_EQ(info.requiredFlags, static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    EXPECT_EQ(info.preferredFlags, static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT));
    EXPECT_NE(info.flags & VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT, 0U)
      << "VMA keeps lazily allocated memory apart only in a dedicated allocation";
}

TEST(ImageAllocationUnit, AnImageThatOutlivesItsPassAsksForTheRequiredMemoryAlone)
{
    const VmaAllocationCreateInfo info =
      imageAllocationInfo(vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
        vk::MemoryPropertyFlagBits::eDeviceLocal);
    EXPECT_EQ(info.requiredFlags, static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    EXPECT_EQ(info.preferredFlags, 0U);
    EXPECT_EQ(info.flags, 0U);
}
