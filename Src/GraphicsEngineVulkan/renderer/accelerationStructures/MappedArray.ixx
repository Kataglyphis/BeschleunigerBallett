module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.mapped_array;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;

export namespace Kataglyphis::VulkanRendererInternals {

// Records one image's frame reads, which the CPU writes in place once that image's last frame is done; it only grows.
class MappedArray
{
  public:
    // False when the memory is not mapped. A descriptor may name no empty buffer, so `bytes` must not be empty.
    [[nodiscard]] bool write(const std::shared_ptr<VulkanDevice> &device,
      const debug::ObjectName &name,
      std::span<const std::uint8_t> bytes);
    [[nodiscard]] vk::Buffer getBuffer() const { return buffer.getBuffer(); }

  private:
    VulkanBuffer buffer;
    std::size_t capacity = 0;
};

}// namespace Kataglyphis::VulkanRendererInternals
