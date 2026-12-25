module;
#include <memory>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.buffer;

// create() takes a debug::ObjectName.
export import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;

export namespace Kataglyphis {
class VulkanBuffer
{
  public:
    VulkanBuffer();
    VulkanBuffer(const VulkanBuffer &) = delete;
    VulkanBuffer &operator=(const VulkanBuffer &) = delete;
    VulkanBuffer(VulkanBuffer &&other) noexcept;
    VulkanBuffer &operator=(VulkanBuffer &&other) noexcept;

    // buffer_preferred_flags steer VMA among the memory types that have every required flag, never past them.
    // The name is what a capture, a validation message and VMA's statistics call the buffer.
    void create(const std::shared_ptr<VulkanDevice> &vulkanDevice,
      const debug::ObjectName &name,
      vk::DeviceSize buffer_size,
      vk::BufferUsageFlags buffer_usage_flags,
      vk::MemoryPropertyFlags buffer_propertiy_flags,
      vk::MemoryAllocateFlags buffer_allocate_flags = {},
      vk::MemoryPropertyFlags buffer_preferred_flags = {});

    /// create(), but false and no buffer where the device has no memory for it, for what the engine can do without.
    [[nodiscard]] bool tryCreate(const std::shared_ptr<VulkanDevice> &vulkanDevice,
      const debug::ObjectName &name,
      vk::DeviceSize buffer_size,
      vk::BufferUsageFlags buffer_usage_flags,
      vk::MemoryPropertyFlags buffer_propertiy_flags);

    void cleanUp();

    vk::Buffer &getBuffer() { return buffer; };
    [[nodiscard]] const vk::Buffer &getBuffer() const { return buffer; };
    // Host-visible buffers are created persistently mapped
    // (VMA_ALLOCATION_CREATE_MAPPED_BIT); returns nullptr for device-local
    // buffers. Valid until cleanUp()/destruction; no unmap necessary.
    void *getMappedData() const { return mappedData; };

    ~VulkanBuffer();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    vk::Buffer buffer{};
    VmaAllocation allocation{ VK_NULL_HANDLE };
    void *mappedData{ nullptr };

    bool created{ false };

    [[nodiscard]] VkResult allocate(const std::shared_ptr<VulkanDevice> &vulkanDevice,
      const debug::ObjectName &name,
      vk::DeviceSize buffer_size,
      vk::BufferUsageFlags buffer_usage_flags,
      vk::MemoryPropertyFlags buffer_propertiy_flags,
      vk::MemoryPropertyFlags buffer_preferred_flags);
};
}// namespace Kataglyphis
