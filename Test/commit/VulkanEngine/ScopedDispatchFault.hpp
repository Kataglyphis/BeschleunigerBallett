#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace Kataglyphis::TestSupport {

enum class DispatchFault : std::uint8_t {
    Allocate,
    Begin,
    End,
    Reset,
    Submit,
    Wait,
    CreateFence,
    DeviceIdle,
    QueueIdle,
    Acquire,
    FenceStatus,
    SetObjectName,
    CreateDevice,
    Count
};

// A frame's and a screenshot's command buffers are reset and reused; a single-use upload's never are.
enum class FaultedBuffers : std::uint8_t { Any, ResetInScope };

// Fails calls of a dispatcher entry as a driver would, without making them, so the engine's own result check runs.
namespace dispatch_faults {
    // A dispatcher entry hooked while any scope needs it; the last one out puts the real entry back.
    template<typename Pfn> struct Route
    {
        Pfn real = nullptr;
        int users = 0;

        void install(Pfn &slot, Pfn hook)
        {
            if (users++ == 0) { real = std::exchange(slot, hook); }
        }
        void remove(Pfn &slot)
        {
            if (--users == 0) { slot = std::exchange(real, nullptr); }
        }
    };

    struct Entry
    {
        std::atomic<int> calls{ 0 };
        // The call that fails, counted from 1; 0 fails every call.
        int fail_call = 0;
        VkResult failure = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        FaultedBuffers buffers = FaultedBuffers::Any;
        bool armed = false;
    };
    inline std::array<Entry, static_cast<std::size_t>(DispatchFault::Count)> entries;
    inline std::mutex reset_mutex;
    inline std::vector<VkCommandBuffer> reset_buffers;
    inline std::atomic<int> reset_watchers{ 0 };
    inline std::atomic<int> freed{ 0 };

    inline Route<PFN_vkAllocateCommandBuffers> allocate_route;
    inline Route<PFN_vkBeginCommandBuffer> begin_route;
    inline Route<PFN_vkEndCommandBuffer> end_route;
    inline Route<PFN_vkResetCommandBuffer> reset_route;
    inline Route<PFN_vkQueueSubmit2> submit_route;
    inline Route<PFN_vkWaitSemaphores> wait_route;
    inline Route<PFN_vkCreateFence> create_fence_route;
    inline Route<PFN_vkDeviceWaitIdle> device_idle_route;
    inline Route<PFN_vkQueueWaitIdle> queue_idle_route;
    inline Route<PFN_vkAcquireNextImageKHR> acquire_route;
    inline Route<PFN_vkGetFenceStatus> fence_status_route;
    inline Route<PFN_vkSetDebugUtilsObjectNameEXT> object_name_route;
    inline Route<PFN_vkCreateDevice> create_device_route;
    inline Route<PFN_vkFreeCommandBuffers> free_route;

    inline Entry &entry(DispatchFault fault) { return entries[static_cast<std::size_t>(fault)]; }

    inline bool counted(DispatchFault fault, VkCommandBuffer commands)
    {
        if (entry(fault).buffers == FaultedBuffers::Any) { return true; }
        const std::lock_guard<std::mutex> lock(reset_mutex);
        return std::find(reset_buffers.begin(), reset_buffers.end(), commands) != reset_buffers.end();
    }

    inline bool failsNow(DispatchFault fault)
    {
        Entry &armed = entry(fault);
        if (!armed.armed) { return false; }
        const int call = ++armed.calls;
        return armed.fail_call == 0 || call == armed.fail_call;
    }

    inline VKAPI_ATTR VkResult VKAPI_CALL allocate(VkDevice device,
      const VkCommandBufferAllocateInfo *info,
      VkCommandBuffer *buffers)
    {
        return failsNow(DispatchFault::Allocate) ? entry(DispatchFault::Allocate).failure
                                                 : allocate_route.real(device, info, buffers);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL begin(VkCommandBuffer commands, const VkCommandBufferBeginInfo *info)
    {
        return counted(DispatchFault::Begin, commands) && failsNow(DispatchFault::Begin)
                 ? entry(DispatchFault::Begin).failure
                 : begin_route.real(commands, info);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL end(VkCommandBuffer commands)
    {
        return counted(DispatchFault::End, commands) && failsNow(DispatchFault::End) ? entry(DispatchFault::End).failure
                                                                                     : end_route.real(commands);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL reset(VkCommandBuffer commands, VkCommandBufferResetFlags flags)
    {
        if (reset_watchers > 0) {
            const std::lock_guard<std::mutex> lock(reset_mutex);
            reset_buffers.push_back(commands);
        }
        return failsNow(DispatchFault::Reset) ? entry(DispatchFault::Reset).failure : reset_route.real(commands, flags);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue queue,
      uint32_t count,
      const VkSubmitInfo2 *submits,
      VkFence fence)
    {
        return failsNow(DispatchFault::Submit) ? entry(DispatchFault::Submit).failure
                                               : submit_route.real(queue, count, submits, fence);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL wait(VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout)
    {
        return failsNow(DispatchFault::Wait) ? entry(DispatchFault::Wait).failure
                                             : wait_route.real(device, info, timeout);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL createFence(VkDevice device,
      const VkFenceCreateInfo *info,
      const VkAllocationCallbacks *allocator,
      VkFence *fence)
    {
        return failsNow(DispatchFault::CreateFence) ? entry(DispatchFault::CreateFence).failure
                                                    : create_fence_route.real(device, info, allocator, fence);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL deviceIdle(VkDevice device)
    {
        return failsNow(DispatchFault::DeviceIdle) ? entry(DispatchFault::DeviceIdle).failure
                                                   : device_idle_route.real(device);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL queueIdle(VkQueue queue)
    {
        return failsNow(DispatchFault::QueueIdle) ? entry(DispatchFault::QueueIdle).failure
                                                  : queue_idle_route.real(queue);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL acquire(VkDevice device,
      VkSwapchainKHR swapchain,
      uint64_t timeout,
      VkSemaphore semaphore,
      VkFence fence,
      uint32_t *index)
    {
        return failsNow(DispatchFault::Acquire)
                 ? entry(DispatchFault::Acquire).failure
                 : acquire_route.real(device, swapchain, timeout, semaphore, fence, index);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL fenceStatus(VkDevice device, VkFence fence)
    {
        return failsNow(DispatchFault::FenceStatus) ? entry(DispatchFault::FenceStatus).failure
                                                    : fence_status_route.real(device, fence);
    }
    inline VKAPI_ATTR VkResult VKAPI_CALL objectName(VkDevice device, const VkDebugUtilsObjectNameInfoEXT *info)
    {
        return failsNow(DispatchFault::SetObjectName) ? entry(DispatchFault::SetObjectName).failure
                                                      : object_name_route.real(device, info);
    }
    // An instance's entry, so a device that becomes current leaves the hook in place.
    inline VKAPI_ATTR VkResult VKAPI_CALL createDevice(VkPhysicalDevice physical,
      const VkDeviceCreateInfo *info,
      const VkAllocationCallbacks *allocator,
      VkDevice *device)
    {
        return failsNow(DispatchFault::CreateDevice) ? entry(DispatchFault::CreateDevice).failure
                                                     : create_device_route.real(physical, info, allocator, device);
    }
    inline VKAPI_ATTR void VKAPI_CALL freeBuffers(VkDevice device,
      VkCommandPool pool,
      uint32_t count,
      const VkCommandBuffer *buffers)
    {
        freed += static_cast<int>(count);
        free_route.real(device, pool, count, buffers);
    }

    template<typename Pfn> void reroute(Route<Pfn> &route, Pfn &slot, Pfn hook, bool install)
    {
        if (install) {
            route.install(slot, hook);
        } else {
            route.remove(slot);
        }
    }

    inline void route(DispatchFault fault, bool install)
    {
        auto &dispatcher = VULKAN_HPP_DEFAULT_DISPATCHER;
        switch (fault) {
        case DispatchFault::Allocate:
            reroute(allocate_route, dispatcher.vkAllocateCommandBuffers, &allocate, install);
            break;
        case DispatchFault::Begin:
            reroute(begin_route, dispatcher.vkBeginCommandBuffer, &begin, install);
            break;
        case DispatchFault::End:
            reroute(end_route, dispatcher.vkEndCommandBuffer, &end, install);
            break;
        case DispatchFault::Reset:
            reroute(reset_route, dispatcher.vkResetCommandBuffer, &reset, install);
            break;
        case DispatchFault::Submit:
            reroute(submit_route, dispatcher.vkQueueSubmit2, &submit, install);
            break;
        case DispatchFault::Wait:
            reroute(wait_route, dispatcher.vkWaitSemaphores, &wait, install);
            break;
        case DispatchFault::CreateFence:
            reroute(create_fence_route, dispatcher.vkCreateFence, &createFence, install);
            break;
        case DispatchFault::DeviceIdle:
            reroute(device_idle_route, dispatcher.vkDeviceWaitIdle, &deviceIdle, install);
            break;
        case DispatchFault::QueueIdle:
            reroute(queue_idle_route, dispatcher.vkQueueWaitIdle, &queueIdle, install);
            break;
        case DispatchFault::Acquire:
            reroute(acquire_route, dispatcher.vkAcquireNextImageKHR, &acquire, install);
            break;
        case DispatchFault::FenceStatus:
            reroute(fence_status_route, dispatcher.vkGetFenceStatus, &fenceStatus, install);
            break;
        case DispatchFault::SetObjectName:
            reroute(object_name_route, dispatcher.vkSetDebugUtilsObjectNameEXT, &objectName, install);
            break;
        case DispatchFault::CreateDevice:
            reroute(create_device_route, dispatcher.vkCreateDevice, &createDevice, install);
            break;
        case DispatchFault::Count:
            break;
        }
    }

    // The first watcher starts the record of reset buffers; resets stay hooked while any watcher lives.
    inline void watchResets(bool start)
    {
        if (start && reset_watchers++ == 0) {
            const std::lock_guard<std::mutex> lock(reset_mutex);
            reset_buffers.clear();
        }
        route(DispatchFault::Reset, start);
        if (!start) { --reset_watchers; }
    }
}// namespace dispatch_faults

// Armed for the scope's life; scopes nest, but one dispatcher entry takes one fault at a time.
class ScopedDispatchFault
{
  public:
    ScopedDispatchFault(DispatchFault in_fault,
      int failCall,
      VkResult failure,
      FaultedBuffers buffers = FaultedBuffers::Any)
      : fault(in_fault), watchesResets(buffers == FaultedBuffers::ResetInScope)
    {
        dispatch_faults::Entry &armed = dispatch_faults::entry(fault);
        if (armed.armed) { ADD_FAILURE() << "a second fault on one dispatcher entry would overwrite the first"; }
        armed.calls = 0;
        armed.fail_call = failCall;
        armed.failure = failure;
        armed.buffers = buffers;
        armed.armed = true;
        if (watchesResets) { dispatch_faults::watchResets(true); }
        dispatch_faults::route(fault, true);
    }
    ScopedDispatchFault(const ScopedDispatchFault &) = delete;
    ScopedDispatchFault &operator=(const ScopedDispatchFault &) = delete;
    ScopedDispatchFault(ScopedDispatchFault &&) = delete;
    ScopedDispatchFault &operator=(ScopedDispatchFault &&) = delete;
    ~ScopedDispatchFault()
    {
        dispatch_faults::route(fault, false);
        if (watchesResets) { dispatch_faults::watchResets(false); }
        dispatch_faults::Entry &armed = dispatch_faults::entry(fault);
        armed.armed = false;
        armed.buffers = FaultedBuffers::Any;
    }

    // The calls the fault counted, the failed one included.
    [[nodiscard]] int calls() const { return dispatch_faults::entry(fault).calls; }

  private:
    DispatchFault fault;
    bool watchesResets;
};

// Counts the command buffers freed through the dispatcher while it lives, so a test sees a failed path free its own.
class ScopedFreedCommandBuffers
{
  public:
    ScopedFreedCommandBuffers() : before(dispatch_faults::freed)
    {
        dispatch_faults::reroute(dispatch_faults::free_route,
          VULKAN_HPP_DEFAULT_DISPATCHER.vkFreeCommandBuffers,
          &dispatch_faults::freeBuffers,
          true);
    }
    ScopedFreedCommandBuffers(const ScopedFreedCommandBuffers &) = delete;
    ScopedFreedCommandBuffers &operator=(const ScopedFreedCommandBuffers &) = delete;
    ScopedFreedCommandBuffers(ScopedFreedCommandBuffers &&) = delete;
    ScopedFreedCommandBuffers &operator=(ScopedFreedCommandBuffers &&) = delete;
    ~ScopedFreedCommandBuffers()
    {
        dispatch_faults::reroute(dispatch_faults::free_route,
          VULKAN_HPP_DEFAULT_DISPATCHER.vkFreeCommandBuffers,
          &dispatch_faults::freeBuffers,
          false);
    }

    [[nodiscard]] int freed() const { return dispatch_faults::freed - before; }

  private:
    int before;
};

}// namespace Kataglyphis::TestSupport
