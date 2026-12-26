module;

#include "common/ResultReturningCalls.hpp"
#include "spdlog/spdlog.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.command_buffer_manager;

import kataglyphis.vulkan.debug;

namespace {
std::atomic<std::uint64_t> single_use_submits{ 0 };
}// namespace

auto Kataglyphis::VulkanRendererInternals::CommandBufferManager::singleUseSubmitCount() -> std::uint64_t
{ return single_use_submits.load(); }

auto Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(vk::Device device,
  vk::CommandPool command_pool) -> vk::CommandBuffer
{
    if (!command_pool) {
        spdlog::error("beginCommandBuffer called with VK_NULL_HANDLE commandPool!");
        return vk::CommandBuffer{};
    }

    // command buffer to hold transfer commands
    vk::CommandBuffer command_buffer{};

    // command buffer details
    vk::CommandBufferAllocateInfo alloc_info{};
    alloc_info.level = vk::CommandBufferLevel::ePrimary;
    alloc_info.commandPool = command_pool;
    alloc_info.commandBufferCount = 1;

    // allocate command buffer from pool
    std::array<vk::CommandBuffer, 1> buffers{};
    vk::Result const result = device.allocateCommandBuffers(&alloc_info, buffers.data());
    if (result != vk::Result::eSuccess) {
        spdlog::default_logger_raw()->log(
          spdlog::level::err, "Failed to allocate command buffer! (vk::Result={})", static_cast<int>(result));
        return vk::CommandBuffer{};
    }
    command_buffer = buffers[0];
    debug::nameObject(device, command_buffer, "single-use commands");

    // infromation to begin the command buffer record
    vk::CommandBufferBeginInfo begin_info{};
    // we are only using the command buffer once, so set up for one time submit
    begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;

    // begin recording transfer commands
    vk::Result const begin_result = command_buffer.begin(&begin_info);
    if (begin_result != vk::Result::eSuccess) {
        spdlog::default_logger_raw()->log(
          spdlog::level::err, "Failed to begin command buffer! (vk::Result={})", static_cast<int>(begin_result));
        device.freeCommandBuffers(command_pool, 1, &command_buffer);
        return vk::CommandBuffer{};
    }

    return command_buffer;
}

auto Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(vk::Device device,
  vk::CommandPool command_pool,
  vk::Queue queue,
  vk::CommandBuffer &command_buffer) -> bool
{
    if (!command_buffer) {
        spdlog::default_logger_raw()->log(spdlog::level::err, "Cannot submit null command buffer.");
        return false;
    }

    vk::Result const end_result = Kataglyphis::endCommandBuffer(command_buffer);
    if (end_result != vk::Result::eSuccess) {
        spdlog::default_logger_raw()->log(
          spdlog::level::err, "Failed to end command buffer! (vk::Result={})", static_cast<int>(end_result));
        // Never submitted, so nothing is pending and freeing it is legal.
        device.freeCommandBuffers(command_pool, 1, &command_buffer);
        command_buffer = vk::CommandBuffer{};
        return false;
    }

    // queue submission information
    vk::SubmitInfo submit_info{};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command_buffer;

    // A fence waits for this submission only, still synchronous, without serializing a frame in flight like waitIdle().
    vk::FenceCreateInfo fence_create_info{};
    vk::Fence fence{};
    vk::Result const fence_result = device.createFence(&fence_create_info, nullptr, &fence);
    if (fence_result != vk::Result::eSuccess) {
        spdlog::default_logger_raw()->log(spdlog::level::warn,
          "Failed to create submit fence, falling back to queue.waitIdle()! (vk::Result={})",
          static_cast<int>(fence_result));
        fence = vk::Fence{};
    }
    debug::nameObject(device, fence, "single-use submit");

    vk::Result const submit_result = queue.submit(1, &submit_info, fence);
    if (submit_result != vk::Result::eSuccess) {
        spdlog::default_logger_raw()->log(
          spdlog::level::err, "Failed to submit to queue! (vk::Result={})", static_cast<int>(submit_result));
        if (fence) { device.destroyFence(fence); }
        // A failed submission leaves nothing pending, so free rather than leak.
        device.freeCommandBuffers(command_pool, 1, &command_buffer);
        command_buffer = vk::CommandBuffer{};
        return false;
    }
    single_use_submits.fetch_add(1);

    vk::Result waited = vk::Result::eSuccess;
    if (fence) {
        waited = device.waitForFences(1, &fence, VK_TRUE, UINT64_MAX);
        if (waited != vk::Result::eSuccess) {
            spdlog::default_logger_raw()->log(spdlog::level::err,
              "Failed to wait for submit fence, falling back to queue.waitIdle()! (vk::Result={})",
              static_cast<int>(waited));
            waited = Kataglyphis::waitQueueIdle(queue);
        }
        device.destroyFence(fence);
    } else {
        waited = Kataglyphis::waitQueueIdle(queue);
    }
    if (waited != vk::Result::eSuccess) {
        // The work may still be pending, so the buffer stays allocated; the pool's destruction frees it.
        spdlog::default_logger_raw()->log(
          spdlog::level::err, "The submit never finished (vk::Result={}).", static_cast<int>(waited));
        command_buffer = vk::CommandBuffer{};
        return false;
    }

    // Every path above has waited, so the buffer is not pending and freeing it is legal.
    device.freeCommandBuffers(command_pool, 1, &command_buffer);
    command_buffer = vk::CommandBuffer{};
    return true;
}

auto Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitWithoutWaiting(vk::Device device,
  vk::CommandPool command_pool,
  vk::Queue queue,
  vk::CommandBuffer &command_buffer) -> vk::Result
{
    vk::Result result = Kataglyphis::endCommandBuffer(command_buffer);
    if (result == vk::Result::eSuccess) {
        const vk::CommandBufferSubmitInfo command_info{ command_buffer };
        vk::SubmitInfo2 submit_info{};
        submit_info.commandBufferInfoCount = 1;
        submit_info.pCommandBufferInfos = &command_info;
        result = queue.submit2(1, &submit_info, vk::Fence{});
    }
    if (result != vk::Result::eSuccess) {
        // Never submitted, so nothing is pending and freeing it is legal.
        device.freeCommandBuffers(command_pool, 1, &command_buffer);
        command_buffer = vk::CommandBuffer{};
    }
    return result;
}
