module;

#include "common/Utilities.hpp"
#include "spdlog/spdlog.h"
#include "vulkan_base/UploadRoute.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.upload_queue;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;

using namespace Kataglyphis;

namespace {
auto createTimeline(vk::Device device, const char *name) -> vk::Semaphore
{
    vk::SemaphoreTypeCreateInfo type_info{ vk::SemaphoreType::eTimeline, 0 };
    vk::SemaphoreCreateInfo create_info{};
    create_info.pNext = &type_info;
    const vk::Semaphore semaphore =
      vkCheck(device.createSemaphore(create_info), "Failed to create an upload timeline!");
    debug::nameObject(device, semaphore, name);
    return semaphore;
}

auto beginOneSubmit(vk::Device device, vk::CommandPool pool, const char *name) -> vk::CommandBuffer
{
    vk::CommandBufferAllocateInfo alloc_info{ pool, vk::CommandBufferLevel::ePrimary, 1 };
    std::array<vk::CommandBuffer, 1> buffers{};
    if (device.allocateCommandBuffers(&alloc_info, buffers.data()) != vk::Result::eSuccess) {
        spdlog::error("UploadQueue: no command buffer for the {}.", name);
        return {};
    }
    debug::nameObject(device, buffers[0], name);
    const vk::CommandBufferBeginInfo begin_info{ vk::CommandBufferUsageFlagBits::eOneTimeSubmit };
    if (buffers[0].begin(&begin_info) != vk::Result::eSuccess) {
        spdlog::error("UploadQueue: the {} did not begin.", name);
        device.freeCommandBuffers(pool, buffers[0]);
        return {};
    }
    return buffers[0];
}

// Under VULKAN_HPP_NO_EXCEPTIONS vk::CommandBuffer::end() asserts on a failure instead of returning it.
auto endCommands(vk::CommandBuffer commands) -> vk::Result
{
    return static_cast<vk::Result>(
      VULKAN_HPP_DEFAULT_DISPATCHER.vkEndCommandBuffer(static_cast<VkCommandBuffer>(commands)));
}
}// namespace

Kataglyphis::UploadQueue::UploadQueue(std::shared_ptr<VulkanDevice> in_device,// DEVICE_SINK_OK: moved into member
  vk::CommandPool in_upload_pool,
  vk::CommandPool in_acquire_pool)
  : device(std::move(in_device)), ownership{ device->getUploadQueueFamily(), device->getGraphicsQueueFamily() },
    upload_queue(device->getUploadQueue()), graphics_queue(device->getGraphicsQueue()), upload_pool(in_upload_pool),
    acquire_pool(in_acquire_pool ? in_acquire_pool : in_upload_pool), split_submits(upload_queue != graphics_queue)
{
    copy_timeline = createTimeline(device->getLogicalDevice(), "upload copies");
    acquire_timeline = createTimeline(device->getLogicalDevice(), "upload acquires");
    const std::vector<vk::QueueFamilyProperties> families = device->getPhysicalDevice().getQueueFamilyProperties();
    const vk::QueueFlags upload_flags =
      ownership.uploadFamily < families.size() ? families[ownership.uploadFamily].queueFlags : vk::QueueFlags{};
    upload_route = uploadRouteKind(ownership, upload_flags);
    spdlog::info("{}", uploadRouteLine(upload_route, ownership));
}

Kataglyphis::UploadQueue::~UploadQueue()
{
    const vk::Device logical = device->getLogicalDevice();
    // On a lost device the wait returns at once, and nothing pending runs any more.
    waitFor(last_point);
    for (const InFlight &fill : in_flight) {
        logical.freeCommandBuffers(upload_pool, fill.upload);
        if (fill.acquire) { logical.freeCommandBuffers(acquire_pool, fill.acquire); }
    }
    in_flight.clear();
    idle_rings.clear();
    logical.destroySemaphore(copy_timeline);
    logical.destroySemaphore(acquire_timeline);
    if (acquire_pool != upload_pool) { logical.destroyCommandPool(acquire_pool); }
    logical.destroyCommandPool(upload_pool);
}

auto Kataglyphis::UploadQueue::begin() -> vk::CommandBuffer
{ return beginOneSubmit(device->getLogicalDevice(), upload_pool, "upload fill"); }

auto Kataglyphis::UploadQueue::takeRing(vk::DeviceSize bytes) -> StagingRing
{
    const auto take_idle = [this, bytes]() -> StagingRing {
        const auto fits = std::find_if(
          idle_rings.begin(), idle_rings.end(), [bytes](const StagingRing &ring) { return ring.bytes >= bytes; });
        if (fits == idle_rings.end()) { return {}; }
        StagingRing ring = std::move(*fits);
        idle_rings.erase(fits);
        return ring;
    };
    retireReached();
    if (StagingRing ring = take_idle(); ring.bytes > 0) { return ring; }
    if (ringsInFlight() >= kMaxRingsInFlight) {
        // Bounds the staging memory: the oldest ring's copies end before this fill reuses its bytes.
        const auto holds_ring = [](const InFlight &fill) { return fill.ring.bytes > 0; };
        waitFor(std::find_if(in_flight.begin(), in_flight.end(), holds_ring)->point);
        retireReached();
        if (StagingRing ring = take_idle(); ring.bytes > 0) { return ring; }
    }
    if (ringsInFlight() >= kMaxRingsInFlight) {
        // A wait that ended without the copies, as on a lost device, must not repeat forever.
        spdlog::warn("UploadQueue: the oldest ring's copies did not end; this fill takes a ring past the bound.");
    }
    // An idle ring too small for this fill only holds memory.
    idle_rings.clear();
    StagingRing ring;
    ring.buffer.create(device,
      "upload staging ring",
      bytes,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    if (ring.buffer.getMappedData() == nullptr) {
        ring.buffer.cleanUp();
        return ring;
    }
    ring.bytes = bytes;
    return ring;
}

auto Kataglyphis::UploadQueue::ringsInFlight() const -> std::size_t
{
    return static_cast<std::size_t>(
      std::count_if(in_flight.begin(), in_flight.end(), [](const InFlight &fill) { return fill.ring.bytes > 0; }));
}

auto Kataglyphis::UploadQueue::submitOne(vk::Queue queue,
  vk::CommandBuffer commands,
  const vk::SemaphoreSubmitInfo *wait,
  const vk::SemaphoreSubmitInfo &signal) -> bool
{
    const vk::CommandBufferSubmitInfo command_info{ commands };
    vk::SubmitInfo2 submit_info{};
    submit_info.waitSemaphoreInfoCount = wait != nullptr ? 1U : 0U;
    submit_info.pWaitSemaphoreInfos = wait;
    submit_info.commandBufferInfoCount = 1;
    submit_info.pCommandBufferInfos = &command_info;
    submit_info.signalSemaphoreInfoCount = 1;
    submit_info.pSignalSemaphoreInfos = &signal;
    // The count-and-pointer overloads return a failure; the enhanced ones assert on it without exceptions.
    const vk::Result result = queue.submit2(1, &submit_info, vk::Fence{});
    if (result != vk::Result::eSuccess) {
        spdlog::error("UploadQueue: a fill's submit failed (vk::Result={}).", static_cast<int>(result));
        return false;
    }
    return true;
}

auto Kataglyphis::UploadQueue::submit(vk::CommandBuffer commands,
  StagingRing &&ring,
  std::span<const UploadedImage> images,
  std::span<const vk::Buffer> buffers) -> UploadPoint
{
    const vk::Device logical = device->getLogicalDevice();
    const auto fail = [&](vk::CommandBuffer acquire) -> UploadPoint {
        logical.freeCommandBuffers(upload_pool, commands);
        if (acquire) { logical.freeCommandBuffers(acquire_pool, acquire); }
        if (ring.bytes > 0) { idle_rings.push_back(std::move(ring)); }
        return {};
    };
    // Recorded before the copies are submitted: a release whose acquire could not be recorded would strand them.
    vk::CommandBuffer acquire{};
    if (split_submits) {
        acquire = beginOneSubmit(logical, acquire_pool, "upload acquire");
        if (!acquire) { return fail({}); }
        recordHandOver(acquire, uploadAcquire(images, buffers, ownership));
        if (endCommands(acquire) != vk::Result::eSuccess) {
            spdlog::error("UploadQueue: the upload acquire did not end.");
            return fail(acquire);
        }
    }
    recordHandOver(commands, uploadRelease(images, buffers, ownership));
    const UploadPoint copied{ last_point.copied + 1, last_point.acquired };
    const vk::SemaphoreSubmitInfo copy_signal{ copy_timeline, copied.copied, vk::PipelineStageFlagBits2::eAllCommands };
    if (endCommands(commands) != vk::Result::eSuccess) {
        spdlog::error("UploadQueue: the upload fill did not end.");
        return fail(acquire);
    }
    if (!submitOne(split_submits ? upload_queue : graphics_queue, commands, nullptr, copy_signal)) {
        return fail(acquire);
    }
    last_point = copied;
    ++submits;
    in_flight.push_back(InFlight{ copied, std::move(ring), commands, {} });
    if (!split_submits) { return copied; }

    // The acquire's wait orders it, and through its barrier every later graphics command, after the copies.
    const vk::SemaphoreSubmitInfo wait{ copy_timeline, copied.copied, kUploadAcquireStage };
    const vk::SemaphoreSubmitInfo acquire_signal{
        acquire_timeline, copied.acquired + 1, vk::PipelineStageFlagBits2::eAllCommands
    };
    if (!submitOne(graphics_queue, acquire, &wait, acquire_signal)) {
        // Only a lost device or no memory gets here; the buffers' contents are then undefined, as a failed fill's.
        logical.freeCommandBuffers(acquire_pool, acquire);
        waitFor(copied);
        retireReached();
        return {};
    }
    last_point.acquired = copied.acquired + 1;
    in_flight.back().point = last_point;
    in_flight.back().acquire = acquire;
    return last_point;
}

auto Kataglyphis::UploadQueue::completedPoint() const -> UploadPoint
{
    const vk::Device logical = device->getLogicalDevice();
    UploadPoint completed;
    // A lost device runs nothing more, so everything submitted counts as done.
    if (logical.getSemaphoreCounterValue(copy_timeline, &completed.copied) != vk::Result::eSuccess
        || logical.getSemaphoreCounterValue(acquire_timeline, &completed.acquired) != vk::Result::eSuccess) {
        return last_point;
    }
    return completed;
}

auto Kataglyphis::UploadQueue::reached(const UploadPoint &point) const -> bool
{
    const UploadPoint completed = completedPoint();
    return completed.copied >= point.copied && completed.acquired >= point.acquired;
}

void Kataglyphis::UploadQueue::waitFor(const UploadPoint &point)
{
    if (point.empty() || reached(point)) { return; }
    ++host_waits;
    const std::array<vk::Semaphore, 2> semaphores{ copy_timeline, acquire_timeline };
    const std::array<std::uint64_t, 2> values{ point.copied, point.acquired };
    const vk::SemaphoreWaitInfo wait_info{ {}, semaphores, values };
    const vk::Result waited = device->getLogicalDevice().waitSemaphores(&wait_info, wait_timeout_ns);
    if (waited != vk::Result::eSuccess) {
        spdlog::error(
          "UploadQueue: waiting for fill {} failed (vk::Result={}).", point.copied, static_cast<int>(waited));
    }
}

void Kataglyphis::UploadQueue::retireReached()
{
    const vk::Device logical = device->getLogicalDevice();
    const UploadPoint completed = completedPoint();
    while (!in_flight.empty() && completed.copied >= in_flight.front().point.copied
           && completed.acquired >= in_flight.front().point.acquired) {
        InFlight &fill = in_flight.front();
        logical.freeCommandBuffers(upload_pool, fill.upload);
        if (fill.acquire) { logical.freeCommandBuffers(acquire_pool, fill.acquire); }
        if (fill.ring.bytes > 0) { idle_rings.push_back(std::move(fill.ring)); }
        in_flight.pop_front();
    }
}

void Kataglyphis::UploadQueue::collect()
{
    retireReached();
    // A load takes its rings within one call, so between frames an idle ring only holds memory.
    idle_rings.clear();
}
