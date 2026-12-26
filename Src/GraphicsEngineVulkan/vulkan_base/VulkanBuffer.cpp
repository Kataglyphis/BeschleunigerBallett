module;
#include <memory>

#include <cstdint>
#include <tuple>
#include <utility>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

#include "common/Utilities.hpp"
#include "spdlog/spdlog.h"

module kataglyphis.vulkan.buffer;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;

Kataglyphis::VulkanBuffer::VulkanBuffer() = default;

Kataglyphis::VulkanBuffer::VulkanBuffer(VulkanBuffer &&other) noexcept
  : device(other.device), buffer(other.buffer), allocation(other.allocation), mappedData(other.mappedData),
    created(other.created)
{
    other.device = nullptr;
    other.buffer = vk::Buffer{};
    other.allocation = VK_NULL_HANDLE;
    other.mappedData = nullptr;
    other.created = false;
}

auto Kataglyphis::VulkanBuffer::operator=(VulkanBuffer &&other) noexcept -> VulkanBuffer &
{
    if (this != &other) {
        cleanUp();

        device = other.device;
        buffer = other.buffer;
        allocation = other.allocation;
        mappedData = other.mappedData;
        created = other.created;

        other.device = nullptr;
        other.buffer = vk::Buffer{};
        other.allocation = VK_NULL_HANDLE;
        other.mappedData = nullptr;
        other.created = false;
    }

    return *this;
}

void Kataglyphis::VulkanBuffer::create(const std::shared_ptr<VulkanDevice> &vulkan_device,
  const debug::ObjectName &name,
  vk::DeviceSize buffer_size,
  vk::BufferUsageFlags buffer_usage_flags,
  vk::MemoryPropertyFlags buffer_propertiy_flags,
  vk::MemoryAllocateFlags buffer_allocate_flags,
  vk::MemoryPropertyFlags buffer_preferred_flags)
{
    // VMA adds the device-address allocate flag itself; the parameter stays for source compatibility.
    std::ignore = buffer_allocate_flags;
    vkCheck(
      allocate(vulkan_device, name, buffer_size, buffer_usage_flags, buffer_propertiy_flags, buffer_preferred_flags),
      "Failed to create buffer via VMA!");
}

bool Kataglyphis::VulkanBuffer::tryCreate(const std::shared_ptr<VulkanDevice> &vulkan_device,
  const debug::ObjectName &name,
  vk::DeviceSize buffer_size,
  vk::BufferUsageFlags buffer_usage_flags,
  vk::MemoryPropertyFlags buffer_propertiy_flags)
{ return allocate(vulkan_device, name, buffer_size, buffer_usage_flags, buffer_propertiy_flags, {}) == VK_SUCCESS; }

VkResult Kataglyphis::VulkanBuffer::allocate(const std::shared_ptr<VulkanDevice> &vulkan_device,
  const debug::ObjectName &name,
  vk::DeviceSize buffer_size,
  vk::BufferUsageFlags buffer_usage_flags,
  vk::MemoryPropertyFlags buffer_propertiy_flags,
  vk::MemoryPropertyFlags buffer_preferred_flags)
{
    cleanUp();

    device = vulkan_device;

    if (buffer_size == 0) {
        buffer_size = 4;// Prevent VUID-VkBufferCreateInfo-size-00912
    }

    // information to create a buffer (doesn't include assigning memory)
    vk::BufferCreateInfo buffer_info{};
    buffer_info.size = buffer_size;
    // multiple types of buffer possible, e.g. vertex buffer
    buffer_info.usage = buffer_usage_flags;
    // similar to swap chain images, can share vertex buffers
    buffer_info.sharingMode = vk::SharingMode::eExclusive;

    // requiredFlags keeps every requested property; host-visible buffers stay mapped for sequential writes.
    VmaAllocationCreateInfo allocation_create_info{};
    allocation_create_info.usage = VMA_MEMORY_USAGE_AUTO;
    allocation_create_info.requiredFlags = static_cast<VkMemoryPropertyFlags>(buffer_propertiy_flags);
    allocation_create_info.preferredFlags = static_cast<VkMemoryPropertyFlags>(buffer_preferred_flags);
    if (buffer_propertiy_flags & vk::MemoryPropertyFlagBits::eHostVisible) {
        allocation_create_info.flags |=
          VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }

    const VkBufferCreateInfo &c_buffer_info = static_cast<const VkBufferCreateInfo &>(buffer_info);
    VkBuffer c_buffer = VK_NULL_HANDLE;
    VmaAllocationInfo allocation_info{};
    // SBT regions and AS scratch consume their addresses directly, so enforce the required alignment.
    const VkResult result = buffer_usage_flags & vk::BufferUsageFlagBits::eShaderDeviceAddress
                              ? vmaCreateBufferWithAlignment(device->getVmaAllocator(),
                                  &c_buffer_info,
                                  &allocation_create_info,
                                  device->getMinDeviceAddressAlignment(),
                                  &c_buffer,
                                  &allocation,
                                  &allocation_info)
                              : vmaCreateBuffer(device->getVmaAllocator(),
                                  &c_buffer_info,
                                  &allocation_create_info,
                                  &c_buffer,
                                  &allocation,
                                  &allocation_info);
    if (result != VK_SUCCESS) { return result; }

    buffer = c_buffer;
    mappedData = allocation_info.pMappedData;
    debug::nameAllocated(device->getLogicalDevice(), device->getVmaAllocator(), allocation, buffer, name);

    created = true;
    return VK_SUCCESS;
}

void Kataglyphis::VulkanBuffer::cleanUp()
{
    if (created && device != nullptr) {
        vmaDestroyBuffer(device->getVmaAllocator(), static_cast<VkBuffer>(buffer), allocation);
    }

    buffer = vk::Buffer{};
    allocation = VK_NULL_HANDLE;
    mappedData = nullptr;
    created = false;
}

Kataglyphis::VulkanBuffer::~VulkanBuffer() { cleanUp(); }
