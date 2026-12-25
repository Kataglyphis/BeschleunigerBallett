#include <gtest/gtest.h>

#include "vulkan_base/SwapchainChoices.hpp"

namespace {

TEST(SwapchainChoicesUnit, VsyncOnPresentsInFifoWhateverTheSurfaceOffers)
{
    const std::vector<vk::PresentModeKHR> modes = {
        vk::PresentModeKHR::eMailbox, vk::PresentModeKHR::eImmediate, vk::PresentModeKHR::eFifo
    };

    EXPECT_EQ(Kataglyphis::chooseBestPresentationMode(modes, true), vk::PresentModeKHR::eFifo);
}

TEST(SwapchainChoicesUnit, VsyncOffPrefersMailboxThenImmediate)
{
    const std::vector<vk::PresentModeKHR> all = {
        vk::PresentModeKHR::eFifo, vk::PresentModeKHR::eImmediate, vk::PresentModeKHR::eMailbox
    };
    EXPECT_EQ(Kataglyphis::chooseBestPresentationMode(all, false), vk::PresentModeKHR::eMailbox)
      << "Immediate tears where Mailbox does not";

    const std::vector<vk::PresentModeKHR> no_mailbox = {
        vk::PresentModeKHR::eFifoRelaxed, vk::PresentModeKHR::eImmediate, vk::PresentModeKHR::eFifo
    };
    EXPECT_EQ(Kataglyphis::chooseBestPresentationMode(no_mailbox, false), vk::PresentModeKHR::eImmediate);
}

TEST(SwapchainChoicesUnit, VsyncOffFallsBackToFifoWithoutAnUncappedMode)
{
    const std::vector<vk::PresentModeKHR> capped = { vk::PresentModeKHR::eFifoRelaxed, vk::PresentModeKHR::eFifo };
    EXPECT_EQ(Kataglyphis::chooseBestPresentationMode(capped, false), vk::PresentModeKHR::eFifo);
    // A failed query leaves the list empty; Fifo is still the one mode every surface has.
    EXPECT_EQ(Kataglyphis::chooseBestPresentationMode({}, false), vk::PresentModeKHR::eFifo);
    EXPECT_EQ(Kataglyphis::chooseBestPresentationMode({}, true), vk::PresentModeKHR::eFifo);
}

TEST(SwapchainChoicesUnit, PicksAnSrgbNonlinearUnormFormat)
{
    const std::vector<vk::SurfaceFormatKHR> formats = {
        { vk::Format::eR16G16B16A16Sfloat, vk::ColorSpaceKHR::eSrgbNonlinear },
        { vk::Format::eB8G8R8A8Unorm, vk::ColorSpaceKHR::eSrgbNonlinear },
        { vk::Format::eR8G8B8A8Unorm, vk::ColorSpaceKHR::eSrgbNonlinear },
    };

    const vk::SurfaceFormatKHR chosen = Kataglyphis::chooseBestSurfaceFormat(formats);
    EXPECT_EQ(chosen.format, vk::Format::eB8G8R8A8Unorm);
    EXPECT_EQ(chosen.colorSpace, vk::ColorSpaceKHR::eSrgbNonlinear);
}

TEST(SwapchainChoicesUnit, TreatsTheSingleUndefinedEntryAsUnrestricted)
{
    const std::vector<vk::SurfaceFormatKHR> formats = { { vk::Format::eUndefined, vk::ColorSpaceKHR::eSrgbNonlinear } };

    const vk::SurfaceFormatKHR chosen = Kataglyphis::chooseBestSurfaceFormat(formats);
    EXPECT_EQ(chosen.format, vk::Format::eR8G8B8A8Unorm);
    EXPECT_EQ(chosen.colorSpace, vk::ColorSpaceKHR::eSrgbNonlinear);
}

TEST(SwapchainChoicesUnit, AnEmptyFormatListYieldsTheDefaultInsteadOfIndexingPastTheEnd)
{
    const std::vector<vk::SurfaceFormatKHR> formats;

    const vk::SurfaceFormatKHR chosen = Kataglyphis::chooseBestSurfaceFormat(formats);
    EXPECT_EQ(chosen.format, vk::Format::eR8G8B8A8Unorm);
    EXPECT_EQ(chosen.colorSpace, vk::ColorSpaceKHR::eSrgbNonlinear);
}

TEST(SwapchainChoicesUnit, AnExoticOnlySurfaceFallsBackToItsFirstFormat)
{
    const std::vector<vk::SurfaceFormatKHR> formats = {
        { vk::Format::eA2B10G10R10UnormPack32, vk::ColorSpaceKHR::eSrgbNonlinear },
        { vk::Format::eR16G16B16A16Sfloat, vk::ColorSpaceKHR::eSrgbNonlinear },
    };

    const vk::SurfaceFormatKHR chosen = Kataglyphis::chooseBestSurfaceFormat(formats);
    EXPECT_EQ(chosen.format, vk::Format::eA2B10G10R10UnormPack32);
    EXPECT_EQ(chosen.colorSpace, vk::ColorSpaceKHR::eSrgbNonlinear);
}

// With VK_EXT_swapchain_colorspace a surface lists HDR formats too, first on some; they are never the SDR pick.
TEST(SwapchainChoicesUnit, AnHdrSurfaceOffersLinearScrgbBesideItsSdrFormat)
{
    const vk::SurfaceFormatKHR scrgb{ vk::Format::eR16G16B16A16Sfloat, vk::ColorSpaceKHR::eExtendedSrgbLinearEXT };
    const vk::SurfaceFormatKHR hdr10{ vk::Format::eA2B10G10R10UnormPack32, vk::ColorSpaceKHR::eHdr10St2084EXT };
    const vk::SurfaceFormatKHR srgb{ vk::Format::eB8G8R8A8Unorm, vk::ColorSpaceKHR::eSrgbNonlinear };
    const vk::SurfaceFormatKHR encoded{ vk::Format::eB8G8R8A8Srgb, vk::ColorSpaceKHR::eSrgbNonlinear };

    EXPECT_EQ(Kataglyphis::hdrSurfaceFormat({ hdr10, scrgb, srgb }), scrgb);
    EXPECT_EQ(Kataglyphis::chooseBestSurfaceFormat({ hdr10, scrgb, srgb }), srgb);
    EXPECT_EQ(Kataglyphis::chooseBestSurfaceFormat({ hdr10, scrgb, encoded }), encoded) << "a fallback in HDR10";
    EXPECT_EQ(Kataglyphis::hdrSurfaceFormat({ hdr10, srgb }), std::nullopt) << "HDR10 alone counts as SDR";
    const vk::SurfaceFormatKHR sixteen_bit_sdr{ vk::Format::eR16G16B16A16Sfloat, vk::ColorSpaceKHR::eSrgbNonlinear };
    EXPECT_EQ(Kataglyphis::hdrSurfaceFormat({ sixteen_bit_sdr, srgb }), std::nullopt);
    EXPECT_EQ(Kataglyphis::hdrSurfaceFormat({}), std::nullopt);
}

TEST(SwapchainChoicesUnit, ClampsAnExtentIntoTheSurfaceMinMax)
{
    vk::SurfaceCapabilitiesKHR capabilities{};
    capabilities.minImageExtent = vk::Extent2D{ 64, 64 };
    capabilities.maxImageExtent = vk::Extent2D{ 4096, 2160 };

    const vk::Extent2D too_small = Kataglyphis::clampSwapExtent(capabilities, 1, 1);
    EXPECT_EQ(too_small.width, 64U);
    EXPECT_EQ(too_small.height, 64U);

    const vk::Extent2D too_large = Kataglyphis::clampSwapExtent(capabilities, 8000, 5000);
    EXPECT_EQ(too_large.width, 4096U);
    EXPECT_EQ(too_large.height, 2160U);

    const vk::Extent2D within_bounds = Kataglyphis::clampSwapExtent(capabilities, 1920, 1080);
    EXPECT_EQ(within_bounds.width, 1920U);
    EXPECT_EQ(within_bounds.height, 1080U);
}

}// namespace
