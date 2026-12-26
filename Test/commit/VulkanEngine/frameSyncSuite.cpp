// A failed create() leaves frame_sync_count at 0, so advanceFrame() must never divide by it.

#include <gtest/gtest.h>

#include <vulkan/vulkan.hpp>

#include "common/Globals.hpp"
#include "renderer/FrameRetireQueue.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

import kataglyphis.vulkan.frame_sync;

namespace {

TEST(FrameSyncUnit, DefaultStateCyclesWithinOneFrame)
{
    Kataglyphis::FrameSync frame_sync;

    EXPECT_EQ(frame_sync.frameSyncCount(), 1U);
    EXPECT_EQ(frame_sync.currentFrame(), 0U);

    frame_sync.advanceFrame();

    EXPECT_EQ(frame_sync.currentFrame(), 0U);
}

TEST(FrameSyncUnit, CleanUpReportsAFullyTornDownState)
{
    Kataglyphis::FrameSync frame_sync;

    frame_sync.cleanUp(vk::Device{});

    EXPECT_EQ(frame_sync.frameSyncCount(), 0U);
    EXPECT_EQ(frame_sync.currentFrame(), 0U);
    EXPECT_TRUE(frame_sync.inFlightFencesEmpty());
    EXPECT_EQ(frame_sync.imageAvailableCount(), 0U);
    EXPECT_EQ(frame_sync.inFlightFenceCount(), 0U);
    EXPECT_EQ(frame_sync.renderFinishedCount(), 0U);
    EXPECT_EQ(frame_sync.imagesInFlightFenceCount(), 0U);
}

TEST(FrameSyncUnit, AdvanceFrameIsSafeWhenSyncCreationFailed)
{
    Kataglyphis::FrameSync frame_sync;
    frame_sync.cleanUp(vk::Device{});

    // Modulo by the zeroed count; must be a no-op.
    frame_sync.advanceFrame();

    EXPECT_EQ(frame_sync.currentFrame(), 0U);
}

TEST(FrameSyncUnit, CreateIsRetriedUntilItSucceeds)
{
    int calls = 0;
    vk::Result const result = Kataglyphis::createWithRetries(Kataglyphis::FRAME_SYNC_CREATE_ATTEMPTS, [&calls] {
        return ++calls < Kataglyphis::FRAME_SYNC_CREATE_ATTEMPTS ? vk::Result::eErrorOutOfDeviceMemory
                                                                 : vk::Result::eSuccess;
    });
    EXPECT_EQ(result, vk::Result::eSuccess);
    EXPECT_EQ(calls, Kataglyphis::FRAME_SYNC_CREATE_ATTEMPTS) << "the last attempt still counts";
}

TEST(FrameSyncUnit, CreateStopsAfterTheAttemptsAndKeepsTheLastFailure)
{
    int calls = 0;
    vk::Result const result = Kataglyphis::createWithRetries(Kataglyphis::FRAME_SYNC_CREATE_ATTEMPTS, [&calls] {
        ++calls;
        return vk::Result::eErrorOutOfHostMemory;
    });
    EXPECT_EQ(result, vk::Result::eErrorOutOfHostMemory) << "the renderer logs it before ending as a lost device";
    EXPECT_EQ(calls, Kataglyphis::FRAME_SYNC_CREATE_ATTEMPTS);
}

TEST(FrameSyncUnit, CreateIsNotRepeatedAfterASuccess)
{
    int calls = 0;
    vk::Result const result = Kataglyphis::createWithRetries(Kataglyphis::FRAME_SYNC_CREATE_ATTEMPTS, [&calls] {
        ++calls;
        return vk::Result::eSuccess;
    });
    EXPECT_EQ(result, vk::Result::eSuccess);
    EXPECT_EQ(calls, 1);
}

TEST(FrameSyncUnit, ResetAndSizeSurvivesCleanUpsCounterReset)
{
    Kataglyphis::FrameSync frame_sync;

    // resetAndSize() calls cleanUp(), which must not clobber the size set afterwards.
    frame_sync.resetAndSize(vk::Device{}, 3);

    EXPECT_EQ(frame_sync.frameSyncCount(), 3U);
    EXPECT_EQ(frame_sync.imageAvailableCount(), 3U);
    EXPECT_EQ(frame_sync.inFlightFenceCount(), 3U);
    EXPECT_EQ(frame_sync.renderFinishedCount(), 3U);
    EXPECT_EQ(frame_sync.imagesInFlightFenceCount(), 3U);

    Kataglyphis::FrameSync single_image_frame_sync;
    single_image_frame_sync.resetAndSize(vk::Device{}, 1);

    EXPECT_EQ(single_image_frame_sync.frameSyncCount(), 1U);
    EXPECT_EQ(single_image_frame_sync.renderFinishedCount(), 1U);
    EXPECT_EQ(single_image_frame_sync.imagesInFlightFenceCount(), 1U);
}

TEST(FrameSyncUnit, ResetAndSizeClampsToMaxFrameDraws)
{
    Kataglyphis::FrameSync frame_sync;

    uint32_t const large_image_count = static_cast<uint32_t>(Kataglyphis::MAX_FRAME_DRAWS) + 10;
    frame_sync.resetAndSize(vk::Device{}, large_image_count);

    EXPECT_EQ(frame_sync.frameSyncCount(), static_cast<uint32_t>(Kataglyphis::MAX_FRAME_DRAWS));
    EXPECT_EQ(frame_sync.imageAvailableCount(), static_cast<uint32_t>(Kataglyphis::MAX_FRAME_DRAWS));
    EXPECT_EQ(frame_sync.inFlightFenceCount(), static_cast<uint32_t>(Kataglyphis::MAX_FRAME_DRAWS));
    EXPECT_EQ(frame_sync.renderFinishedCount(), large_image_count);
    EXPECT_EQ(frame_sync.imagesInFlightFenceCount(), large_image_count);
}

// A scene change retires what it replaced behind the frames already submitted; a later frame must not hold it.
TEST(FrameRetireQueueUnit, AResourceIsReleasedOnlyOnceTheLastFrameBeforeItsRetirementCompletes)
{
    Kataglyphis::FrameSerials serials;
    serials.reset(2);
    Kataglyphis::FrameRetireQueue queue;
    std::vector<int> released;

    std::ignore = serials.markSubmitted(0);
    std::ignore = serials.markSubmitted(1);
    queue.retire(serials.submitted(), [&released] { released.push_back(1); });
    std::ignore = serials.markSubmitted(0);
    queue.retire(serials.submitted(), [&released] { released.push_back(2); });

    // Slot 1 holds frame 2, the last one submitted before the first retirement; slot 0 now holds frame 3.
    serials.markSlotComplete(0);
    EXPECT_EQ(serials.completed(), 3U) << "a signaled fence completes its frame and every earlier one";
    EXPECT_EQ(queue.releaseCompleted(serials.completed()), 2U);
    EXPECT_EQ(released, (std::vector<int>{ 1, 2 })) << "released out of retirement order";

    queue.retire(serials.submitted(), [&released] { released.push_back(3); });
    std::ignore = serials.markSubmitted(1);
    EXPECT_EQ(queue.releaseCompleted(serials.completed()), 1U) << "frame 3 completed before the retirement";
    queue.retire(serials.submitted(), [&released] { released.push_back(4); });
    serials.markSlotComplete(0);
    EXPECT_EQ(queue.releaseCompleted(serials.completed()), 0U) << "released while frame 4 may still read it";
    EXPECT_EQ(queue.size(), 1U);
    serials.markSlotComplete(1);
    EXPECT_EQ(queue.releaseCompleted(serials.completed()), 1U);
    EXPECT_EQ(released, (std::vector<int>{ 1, 2, 3, 4 }));
}

// The first layouts of new targets run between two frames without a fence, and only the next frame's covers them.
TEST(FrameRetireQueueUnit, AnUnfencedSubmitCompletesWithTheNextFrameNotTheLast)
{
    Kataglyphis::FrameSerials serials;
    serials.reset(2);
    Kataglyphis::FrameRetireQueue queue;
    int released = 0;

    std::ignore = serials.markSubmitted(0);
    queue.retire(serials.markUnfenced(), [&released] { ++released; });
    EXPECT_EQ(serials.submitted(), 2U);
    serials.markSlotComplete(0);
    EXPECT_EQ(queue.releaseCompleted(serials.completed()), 0U) << "the frame before it says nothing of the submit";
    std::ignore = serials.markSubmitted(1);
    serials.markSlotComplete(1);
    EXPECT_EQ(queue.releaseCompleted(serials.completed()), 1U);
    EXPECT_EQ(released, 1);
}

TEST(FrameRetireQueueUnit, ARetiredOwnerLivesUntilTheSinkReleasesItAndDiesAtOnceWithoutOne)
{
    std::function<void()> release;
    const auto owned = std::make_shared<int>(7);
    Kataglyphis::retireInto([&release](std::function<void()> handed) { release = std::move(handed); },
      std::make_unique<std::shared_ptr<int>>(owned));
    EXPECT_EQ(owned.use_count(), 2) << "the owner died before the sink released it";
    ASSERT_TRUE(release);
    release();
    EXPECT_EQ(owned.use_count(), 1) << "the release kept the owner, though its entry may still wait";
    Kataglyphis::retireInto({}, std::make_unique<std::shared_ptr<int>>(owned));
    EXPECT_EQ(owned.use_count(), 1) << "an owner without a sink leaked";
}

TEST(FrameRetireQueueUnit, ADrainOrANewSetOfFencesCompletesEveryFrameAndTeardownReleasesTheRest)
{
    Kataglyphis::FrameSerials serials;
    serials.reset(3);
    std::ignore = serials.markSubmitted(0);
    std::ignore = serials.markSubmitted(1);
    EXPECT_EQ(serials.completed(), 0U);
    serials.markIdle();
    EXPECT_EQ(serials.completed(), 2U);
    std::ignore = serials.markSubmitted(2);
    serials.reset(2);
    EXPECT_EQ(serials.completed(), 3U) << "new fences are created only after a drain";
    // A slot past the fences, as during a swapchain recreation, records nothing.
    std::ignore = serials.markSubmitted(5);
    serials.markSlotComplete(5);
    EXPECT_EQ(serials.completed(), 3U);

    int released = 0;
    {
        Kataglyphis::FrameRetireQueue queue;
        queue.retire(serials.submitted(), [&released] { ++released; });
        queue.retire(serials.submitted(), {});
        EXPECT_EQ(queue.size(), 1U) << "an empty release was queued";
    }
    EXPECT_EQ(released, 1) << "the queue's destruction dropped what it held";
}

}// namespace
