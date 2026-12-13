// The upload family's choice and the barriers that hand a fill from it to the graphics queue.
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <vector>
#include <vulkan/vulkan.hpp>

import kataglyphis.vulkan.upload_route;

using Kataglyphis::QueueFamilyShape;
using Kataglyphis::UploadedImage;
using Kataglyphis::UploadOwnership;

namespace {
constexpr vk::Extent3D kAnyTexel{ 1, 1, 1 };
constexpr vk::QueueFlags kGraphics =
  vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute | vk::QueueFlagBits::eTransfer;
constexpr vk::QueueFlags kCompute = vk::QueueFlagBits::eCompute | vk::QueueFlagBits::eTransfer;
constexpr vk::QueueFlags kTransfer = vk::QueueFlagBits::eTransfer;

auto fakeImage(std::uint64_t handle) -> vk::Image { return vk::Image(reinterpret_cast<VkImage>(handle)); }
auto fakeBuffer(std::uint64_t handle) -> vk::Buffer { return vk::Buffer(reinterpret_cast<VkBuffer>(handle)); }
}// namespace

TEST(UploadRouteUnit, TheUploadFamilyIsATransferOnlyOneBeforeAComputeOne)
{
    // A discrete GPU's usual three: graphics, async compute, DMA.
    const std::array<QueueFamilyShape, 3> discrete{
        { { kGraphics, 1, kAnyTexel }, { kCompute, 4, kAnyTexel }, { kTransfer, 2, kAnyTexel } }
    };
    EXPECT_EQ(Kataglyphis::pickUploadFamily(discrete, 0), std::optional<std::uint32_t>(2U));

    const std::array<QueueFamilyShape, 2> no_dma{ { { kGraphics, 1, kAnyTexel }, { kCompute, 4, kAnyTexel } } };
    EXPECT_EQ(Kataglyphis::pickUploadFamily(no_dma, 0), std::optional<std::uint32_t>(1U));

    // llvmpipe's shape: one family does everything, so uploads stay on the graphics queue.
    const std::array<QueueFamilyShape, 1> single{ { { kGraphics, 1, kAnyTexel } } };
    EXPECT_EQ(Kataglyphis::pickUploadFamily(single, 0), std::nullopt);
}

TEST(UploadRouteUnit, TheRouteLineNamesTheRouteAndBothFamilies)
{
    const UploadOwnership dma{ .uploadFamily = 2, .graphicsFamily = 0 };
    const UploadOwnership compute{ .uploadFamily = 1, .graphicsFamily = 0 };
    const UploadOwnership shared{ .uploadFamily = 0, .graphicsFamily = 0 };
    EXPECT_EQ(Kataglyphis::uploadRouteKind(dma, kTransfer), Kataglyphis::UploadRouteKind::TransferFamily);
    EXPECT_EQ(Kataglyphis::uploadRouteKind(compute, kCompute), Kataglyphis::UploadRouteKind::ComputeFamily);
    EXPECT_EQ(Kataglyphis::uploadRouteKind(shared, kGraphics), Kataglyphis::UploadRouteKind::GraphicsQueue);
    EXPECT_EQ(Kataglyphis::uploadRouteKind(shared, kTransfer), Kataglyphis::UploadRouteKind::GraphicsQueue)
      << "one family is the graphics queue whatever its flags";

    EXPECT_EQ(Kataglyphis::uploadRouteLine(Kataglyphis::UploadRouteKind::TransferFamily, dma),
      "Uploads run on a transfer-only queue family, released to the graphics queue: upload queue family 2, graphics "
      "queue family 0.");
    EXPECT_EQ(Kataglyphis::uploadRouteLine(Kataglyphis::UploadRouteKind::ComputeFamily, compute),
      "Uploads run on a compute queue family without graphics, released to the graphics queue: upload queue family 1, "
      "graphics queue family 0.");
    EXPECT_EQ(Kataglyphis::uploadRouteLine(Kataglyphis::UploadRouteKind::GraphicsQueue, shared),
      "Uploads run on the graphics queue: upload queue family 0, graphics queue family 0.");
}

TEST(UploadRouteUnit, AFamilyThatCannotCopyOneTexelOrHasNoQueueIsSkipped)
{
    const std::array<QueueFamilyShape, 4> families{ { { kGraphics, 1, kAnyTexel },
      { kTransfer, 1, vk::Extent3D{ 8, 8, 1 } },
      { kTransfer, 0, kAnyTexel },
      { kGraphics, 1, kAnyTexel } } };
    EXPECT_EQ(Kataglyphis::pickUploadFamily(families, 0), std::nullopt)
      << "a coarse granularity, an empty family and a second graphics family each disqualify";
}

TEST(UploadRouteUnit, AcrossFamiliesEveryResourceIsReleasedAndAcquiredInOnePair)
{
    const UploadOwnership ownership{ .uploadFamily = 2, .graphicsFamily = 0 };
    const std::array<UploadedImage, 2> images{ { { fakeImage(0x10), 5 }, { fakeImage(0x20), 1 } } };
    const std::array<vk::Buffer, 3> buffers{ fakeBuffer(0x30), fakeBuffer(0x40), fakeBuffer(0x50) };
    const Kataglyphis::UploadHandOver release = Kataglyphis::uploadRelease(images, buffers, ownership);
    const Kataglyphis::UploadHandOver acquire = Kataglyphis::uploadAcquire(images, buffers, ownership);

    ASSERT_EQ(release.images.size(), images.size());
    ASSERT_EQ(acquire.images.size(), images.size());
    ASSERT_EQ(release.buffers.size(), buffers.size());
    ASSERT_EQ(acquire.buffers.size(), buffers.size());
    EXPECT_FALSE(release.memory.has_value());
    EXPECT_FALSE(acquire.memory.has_value());
    for (std::size_t i = 0; i < images.size(); ++i) {
        const vk::ImageMemoryBarrier2 &out = release.images[i];
        const vk::ImageMemoryBarrier2 &in = acquire.images[i];
        EXPECT_EQ(out.image, images[i].image);
        EXPECT_EQ(in.image, images[i].image);
        EXPECT_EQ(out.subresourceRange.levelCount, images[i].levels);
        EXPECT_EQ(in.subresourceRange, out.subresourceRange);
        // The pair's layouts must match, and the transition happens once, between the two.
        EXPECT_EQ(out.oldLayout, vk::ImageLayout::eTransferDstOptimal);
        EXPECT_EQ(out.newLayout, vk::ImageLayout::eShaderReadOnlyOptimal);
        EXPECT_EQ(in.oldLayout, out.oldLayout);
        EXPECT_EQ(in.newLayout, out.newLayout);
        EXPECT_EQ(out.srcQueueFamilyIndex, 2U);
        EXPECT_EQ(out.dstQueueFamilyIndex, 0U);
        EXPECT_EQ(in.srcQueueFamilyIndex, 2U);
        EXPECT_EQ(in.dstQueueFamilyIndex, 0U);
        EXPECT_EQ(out.srcStageMask, vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eTransfer));
        EXPECT_EQ(out.srcAccessMask, vk::AccessFlags2(vk::AccessFlagBits2::eTransferWrite));
        // The upload queue has no stage of the graphics queue's readers, so the release names none.
        EXPECT_EQ(out.dstStageMask, vk::PipelineStageFlags2{});
        EXPECT_EQ(in.srcStageMask, Kataglyphis::kUploadAcquireStage);
        EXPECT_EQ(in.dstStageMask, vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands));
    }
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        EXPECT_EQ(release.buffers[i].buffer, buffers[i]);
        EXPECT_EQ(acquire.buffers[i].buffer, buffers[i]);
        EXPECT_EQ(release.buffers[i].srcQueueFamilyIndex, 2U);
        EXPECT_EQ(release.buffers[i].dstQueueFamilyIndex, 0U);
        EXPECT_EQ(acquire.buffers[i].srcQueueFamilyIndex, 2U);
        EXPECT_EQ(acquire.buffers[i].dstQueueFamilyIndex, 0U);
        EXPECT_EQ(release.buffers[i].size, vk::WholeSize);
        EXPECT_EQ(acquire.buffers[i].size, vk::WholeSize);
        EXPECT_EQ(release.buffers[i].dstStageMask, vk::PipelineStageFlags2{});
        EXPECT_EQ(acquire.buffers[i].srcStageMask, Kataglyphis::kUploadAcquireStage);
    }
}

TEST(UploadRouteUnit, OnOneFamilyTheReleaseTransitionsAndOneMemoryBarrierCoversTheBuffers)
{
    const UploadOwnership ownership{ .uploadFamily = 0, .graphicsFamily = 0 };
    const std::array<UploadedImage, 1> images{ { { fakeImage(0x10), 3 } } };
    const std::array<vk::Buffer, 2> buffers{ fakeBuffer(0x30), fakeBuffer(0x40) };
    const Kataglyphis::UploadHandOver release = Kataglyphis::uploadRelease(images, buffers, ownership);
    ASSERT_EQ(release.images.size(), 1U);
    EXPECT_TRUE(release.buffers.empty()) << "one family needs no per-buffer ownership transfer";
    ASSERT_TRUE(release.memory.has_value());
    EXPECT_EQ(release.images[0].srcQueueFamilyIndex, vk::QueueFamilyIgnored);
    EXPECT_EQ(release.images[0].dstQueueFamilyIndex, vk::QueueFamilyIgnored);
    EXPECT_EQ(release.images[0].newLayout, vk::ImageLayout::eShaderReadOnlyOptimal);
    // Every later reader on the queue, raster, ray tracing or an acceleration-structure build, waits on it.
    EXPECT_EQ(release.images[0].dstStageMask, vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands));
    EXPECT_EQ(release.memory->srcAccess, vk::AccessFlags2(vk::AccessFlagBits2::eTransferWrite));
    EXPECT_EQ(release.memory->dstStage, vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands));
    EXPECT_EQ(release.memory->dstAccess, vk::AccessFlags2(vk::AccessFlagBits2::eMemoryRead));

    // Split on one family the graphics side only orders what follows its wait; the layout changed once already.
    const Kataglyphis::UploadHandOver acquire = Kataglyphis::uploadAcquire(images, buffers, ownership);
    EXPECT_TRUE(acquire.images.empty());
    EXPECT_TRUE(acquire.buffers.empty());
    ASSERT_TRUE(acquire.memory.has_value());
    EXPECT_EQ(acquire.memory->srcStage, Kataglyphis::kUploadAcquireStage);
    EXPECT_EQ(acquire.memory->dstStage, vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands));

    EXPECT_TRUE(Kataglyphis::uploadRelease({}, {}, ownership).empty());
    EXPECT_TRUE(Kataglyphis::uploadAcquire({}, {}, ownership).empty());
    EXPECT_FALSE(Kataglyphis::uploadRelease(images, {}, ownership).memory.has_value())
      << "a fill of textures alone needs no buffer barrier";
}
