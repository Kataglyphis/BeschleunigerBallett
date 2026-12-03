#pragma once

#include <vulkan/vulkan.hpp>

// Under VULKAN_HPP_NO_EXCEPTIONS these calls' enhanced overloads assert on a failure; the raw entries return it.
namespace Kataglyphis {

[[nodiscard]] inline vk::Result endCommandBuffer(vk::CommandBuffer commands)
{
    return static_cast<vk::Result>(
      VULKAN_HPP_DEFAULT_DISPATCHER.vkEndCommandBuffer(static_cast<VkCommandBuffer>(commands)));
}

[[nodiscard]] inline vk::Result resetCommandBuffer(vk::CommandBuffer commands)
{
    return static_cast<vk::Result>(
      VULKAN_HPP_DEFAULT_DISPATCHER.vkResetCommandBuffer(static_cast<VkCommandBuffer>(commands), 0));
}

[[nodiscard]] inline vk::Result waitDeviceIdle(vk::Device device)
{ return static_cast<vk::Result>(VULKAN_HPP_DEFAULT_DISPATCHER.vkDeviceWaitIdle(static_cast<VkDevice>(device))); }

[[nodiscard]] inline vk::Result waitQueueIdle(vk::Queue queue)
{ return static_cast<vk::Result>(VULKAN_HPP_DEFAULT_DISPATCHER.vkQueueWaitIdle(static_cast<VkQueue>(queue))); }

// eSuccess once signaled, eNotReady before; a lost device's eErrorDeviceLost reaches the caller.
[[nodiscard]] inline vk::Result fenceStatus(vk::Device device, vk::Fence fence)
{
    return static_cast<vk::Result>(
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetFenceStatus(static_cast<VkDevice>(device), static_cast<VkFence>(fence)));
}

}// namespace Kataglyphis
