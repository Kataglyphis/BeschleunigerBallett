module;

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.mapped_array;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;

auto Kataglyphis::VulkanRendererInternals::MappedArray::write(const std::shared_ptr<VulkanDevice> &device,
  const debug::ObjectName &name,
  std::span<const std::uint8_t> bytes) -> bool
{
    if (capacity < bytes.size()) {
        buffer.create(device,
          name,
          bytes.size(),
          vk::BufferUsageFlagBits::eStorageBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
          {},
          vk::MemoryPropertyFlagBits::eDeviceLocal);
        capacity = bytes.size();
    }
    if (buffer.getMappedData() == nullptr) { return false; }
    std::memcpy(buffer.getMappedData(), bytes.data(), bytes.size());
    return true;
}
