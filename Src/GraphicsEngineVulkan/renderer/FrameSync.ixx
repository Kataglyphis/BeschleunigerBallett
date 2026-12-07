module;

#include <algorithm>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/Globals.hpp"
#include "spdlog/spdlog.h"

export module kataglyphis.vulkan.frame_sync;

import kataglyphis.vulkan.debug;

export namespace Kataglyphis {
// A failed FrameSync::create is tried this often before the run ends as a lost device (owner, 2026-12-05).
inline constexpr int FRAME_SYNC_CREATE_ATTEMPTS = 3;

// Calls create until it succeeds or the attempts run out, and returns its last result.
template<typename Create> vk::Result createWithRetries(int attempts, Create &&create)
{
    vk::Result result = vk::Result::eErrorUnknown;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        result = create();
        if (result == vk::Result::eSuccess) { break; }
    }
    return result;
}


// Owns the renderer's frame-synchronization primitives, extracted verbatim
// from VulkanRenderer. The deliberate split in sizing is the whole point of
// this class and must be preserved:
//   - image_available / in_flight_fences are sized PER FRAME-IN-FLIGHT
//     (frame_sync_count = min(MAX_FRAME_DRAWS, swapchain image count)); the
//     CPU cycles current_frame through this set.
//   - render_finished_by_image / images_in_flight_fences are sized PER
//     SWAPCHAIN IMAGE. A per-frame render-finished semaphore can be waited on
//     before it is signalled across a swapchain recreate, so render-finished
//     is keyed by image, not by frame.
class FrameSync
{
  public:
    FrameSync() = default;
    FrameSync(const FrameSync &) = delete;
    FrameSync &operator=(const FrameSync &) = delete;
    FrameSync(FrameSync &&) = delete;
    FrameSync &operator=(FrameSync &&) = delete;
    ~FrameSync() { cleanUp(owner_device); }

    // Allocates image_available/in_flight_fences sized frame_sync_count and
    // render_finished_by_image/images_in_flight_fences sized imageCount,
    // recreating from scratch (destroys any existing set first). On any
    // creation failure frame_sync_count is set to 0 and the failing result is
    // returned; the renderer retries it (createWithRetries).
    [[nodiscard]] vk::Result create(vk::Device logicalDevice, uint32_t imageCount)
    {
        resetAndSize(logicalDevice, imageCount);

        vk::SemaphoreCreateInfo semaphore_create_info{};

        vk::FenceCreateInfo fence_create_info{};
        fence_create_info.flags = vk::FenceCreateFlagBits::eSignaled;

        for (uint32_t i = 0; i < frame_sync_count; i++) {
            // The pointer overloads return the failure, where the enhanced ones assert first.
            vk::Semaphore image_available_handle{};
            vk::Fence in_flight_fence_handle{};
            vk::Result const image_available_result =
              logicalDevice.createSemaphore(&semaphore_create_info, nullptr, &image_available_handle);
            vk::Result const in_flight_fence_result =
              logicalDevice.createFence(&fence_create_info, nullptr, &in_flight_fence_handle);
            // A failed call leaves its handle undefined, so only a successful one is kept for cleanUp.
            if (image_available_result == vk::Result::eSuccess) { image_available[i] = image_available_handle; }
            if (in_flight_fence_result == vk::Result::eSuccess) { in_flight_fences[i] = in_flight_fence_handle; }

            if (image_available_result != vk::Result::eSuccess || in_flight_fence_result != vk::Result::eSuccess) {
                spdlog::error(
                  fmt::format("Failed to create synchronization objects for frame {} (imageAvailable={}, fence={}).",
                    i,
                    static_cast<int>(image_available_result),
                    static_cast<int>(in_flight_fence_result)));
                cleanUp(logicalDevice);
                return image_available_result != vk::Result::eSuccess ? image_available_result : in_flight_fence_result;
            }

            debug::nameObject(logicalDevice, image_available[i], debug::ObjectName("image available", i));
            debug::nameObject(logicalDevice, in_flight_fences[i], debug::ObjectName("frame in flight", i));
        }

        for (uint32_t image = 0; image < imageCount; ++image) {
            vk::Semaphore render_finished_handle{};
            vk::Result const render_finished_result =
              logicalDevice.createSemaphore(&semaphore_create_info, nullptr, &render_finished_handle);

            if (render_finished_result != vk::Result::eSuccess) {
                spdlog::error(fmt::format("Failed to create render-finished semaphore for swapchain image {} ({}).",
                  image,
                  static_cast<int>(render_finished_result)));
                cleanUp(logicalDevice);
                return render_finished_result;
            }

            render_finished_by_image[image] = render_finished_handle;
            debug::nameObject(
              logicalDevice, render_finished_by_image[image], debug::ObjectName("render finished", image));
        }

        for (uint32_t image = 0; image < imageCount; ++image) { images_in_flight_fences[image] = nullptr; }

        current_frame = 0;
        return vk::Result::eSuccess;
    }

    // Device-free half of create(): tears down any existing set, computes the
    // frame_sync_count/imageCount split and resizes the four handle vectors
    // to match. cleanUp() zeroes frame_sync_count, so the sizing must be
    // computed after it, not before.
    void resetAndSize(vk::Device logicalDevice, uint32_t imageCount)
    {
        cleanUp(logicalDevice);
        owner_device = logicalDevice;

        frame_sync_count = std::min<uint32_t>(static_cast<uint32_t>(Kataglyphis::MAX_FRAME_DRAWS), imageCount);

        image_available.resize(frame_sync_count);
        render_finished_by_image.resize(imageCount);
        in_flight_fences.resize(frame_sync_count);
        images_in_flight_fences.resize(imageCount);
    }

    void cleanUp(vk::Device logicalDevice)
    {
        // Iterate each vector on its own: after a partial create failure their
        // lengths can differ, and a shared loop bound would leak whatever the
        // longer vector still holds.
        for (vk::Semaphore semaphore : render_finished_by_image) {
            if (semaphore) { logicalDevice.destroySemaphore(semaphore); }
        }
        render_finished_by_image.clear();

        for (vk::Semaphore semaphore : image_available) {
            if (semaphore) { logicalDevice.destroySemaphore(semaphore); }
        }
        image_available.clear();

        for (vk::Fence fence : in_flight_fences) {
            if (fence) { logicalDevice.destroyFence(fence); }
        }
        in_flight_fences.clear();
        images_in_flight_fences.clear();

        frame_sync_count = 0;
        current_frame = 0;
    }

    // current_frame = (current_frame + 1) % frame_sync_count; frame_sync_count
    // is min(MAX_FRAME_DRAWS, image count), not MAX_FRAME_DRAWS directly, so a
    // swapchain with fewer images than MAX_FRAME_DRAWS still cycles correctly.
    void advanceFrame()
    {
        // create() can fail (and zero frame_sync_count) after the caller's
        // frameSyncCount()==0 guard has already run this frame; guard the
        // modulo here too so that ordering can never divide by zero.
        if (frame_sync_count == 0) {
            current_frame = 0;
            return;
        }
        current_frame = (current_frame + 1) % frame_sync_count;
    }

    [[nodiscard]] uint32_t currentFrame() const { return current_frame; }
    [[nodiscard]] uint32_t frameSyncCount() const { return frame_sync_count; }

    [[nodiscard]] bool inFlightFencesEmpty() const { return in_flight_fences.empty(); }
    [[nodiscard]] size_t imageAvailableCount() const { return image_available.size(); }
    [[nodiscard]] size_t inFlightFenceCount() const { return in_flight_fences.size(); }
    [[nodiscard]] size_t renderFinishedCount() const { return render_finished_by_image.size(); }
    [[nodiscard]] size_t imagesInFlightFenceCount() const { return images_in_flight_fences.size(); }

    // Handles for the current frame-in-flight (indexed by current_frame).
    // Returned by reference so the draw path can take their address for the
    // waitForFences/resetFences/submit calls that expect a pointer to the
    // stored handle.
    vk::Semaphore &imageAvailableSemaphore() { return image_available[current_frame]; }
    vk::Fence &inFlightFence() { return in_flight_fences[current_frame]; }
    [[nodiscard]] vk::Fence inFlightFenceAt(size_t slot) const
    { return slot < in_flight_fences.size() ? in_flight_fences[slot] : vk::Fence{}; }

    // Handles keyed by swapchain image index.
    vk::Semaphore &renderFinishedSemaphore(uint32_t image_index) { return render_finished_by_image[image_index]; }
    vk::Fence &imageInFlightFence(uint32_t image_index) { return images_in_flight_fences[image_index]; }

  private:
    // The device the handles came from, for the destructor.
    vk::Device owner_device{};
    uint32_t current_frame{ 0 };
    uint32_t frame_sync_count{ 1 };
    std::vector<vk::Semaphore> image_available;
    std::vector<vk::Semaphore> render_finished_by_image;
    std::vector<vk::Fence> in_flight_fences;
    std::vector<vk::Fence> images_in_flight_fences;
};
}// namespace Kataglyphis
