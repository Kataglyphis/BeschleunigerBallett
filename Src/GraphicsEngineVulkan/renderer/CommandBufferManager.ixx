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
/// Submits work ahead of the next frame without a fence: free the buffer once that frame's fence has signaled.
[[nodiscard]] auto endAndSubmitWithoutWaiting(vk::Device device,
  vk::CommandPool command_pool,
  vk::Queue queue,
  vk::CommandBuffer &command_buffer) -> vk::Result;
/// Every endAndSubmitCommandBuffer submit this process made, so a test can count the waits an upload paid.
[[nodiscard]] std::uint64_t singleUseSubmitCount();
}// namespace Kataglyphis::VulkanRendererInternals::CommandBufferManager