module;

#include <cstdint>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.command_buffer_manager;

export namespace Kataglyphis::VulkanRendererInternals::CommandBufferManager {
vk::CommandBuffer beginCommandBuffer(vk::Device device, vk::CommandPool command_pool);
[[nodiscard]] auto endAndSubmitCommandBuffer(vk::Device device,
  vk::CommandPool command_pool,
  vk::Queue queue,
  vk::CommandBuffer &command_buffer) -> bool;
/// Every endAndSubmitCommandBuffer submit this process made, so a test can count what an upload paid.
[[nodiscard]] std::uint64_t singleUseSubmitCount();
}// namespace Kataglyphis::VulkanRendererInternals::CommandBufferManager