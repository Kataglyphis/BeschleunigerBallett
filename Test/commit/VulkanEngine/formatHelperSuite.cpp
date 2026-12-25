// A linear blit needs FILTER_LINEAR, BLIT_SRC and BLIT_DST on optimalTilingFeatures, not just the filter bit.

#include <gtest/gtest.h>

#include "common/FormatHelper.hpp"

static_assert(
  Kataglyphis::supportsMipmapGeneration(vk::FormatFeatureFlagBits::eSampledImageFilterLinear
                                        | vk::FormatFeatureFlagBits::eBlitSrc | vk::FormatFeatureFlagBits::eBlitDst),
  "supportsMipmapGeneration must be usable in a constant expression");

static_assert(Kataglyphis::depthStencilTransitionAspect(vk::Format::eD32SfloatS8Uint)
                == (vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil),
  "depthStencilTransitionAspect must be usable in a constant expression");

namespace {

TEST(FormatHelperUnit, TheScenesTargetFormatsHaveATexelSize)
{
    EXPECT_EQ(Kataglyphis::texelBytes(vk::Format::eR16G16B16A16Sfloat), 8U);
    EXPECT_EQ(Kataglyphis::texelBytes(vk::Format::eD32Sfloat), 4U);
    EXPECT_EQ(Kataglyphis::texelBytes(vk::Format::eR32G32Sfloat), 8U) << "the forward depth's spread";
}

TEST(FormatHelperUnit, AllThreeBlitCapabilitiesAreRequired)
{
    vk::FormatFeatureFlags all = vk::FormatFeatureFlagBits::eSampledImageFilterLinear
                                 | vk::FormatFeatureFlagBits::eBlitSrc | vk::FormatFeatureFlagBits::eBlitDst;
    EXPECT_TRUE(Kataglyphis::supportsMipmapGeneration(all));
}

TEST(FormatHelperUnit, MissingFilterLinearFails)
{
    vk::FormatFeatureFlags flags = vk::FormatFeatureFlagBits::eBlitSrc | vk::FormatFeatureFlagBits::eBlitDst;
    EXPECT_FALSE(Kataglyphis::supportsMipmapGeneration(flags));
}

TEST(FormatHelperUnit, MissingBlitSrcFails)
{
    vk::FormatFeatureFlags flags =
      vk::FormatFeatureFlagBits::eSampledImageFilterLinear | vk::FormatFeatureFlagBits::eBlitDst;
    EXPECT_FALSE(Kataglyphis::supportsMipmapGeneration(flags));
}

TEST(FormatHelperUnit, MissingBlitDstFails)
{
    vk::FormatFeatureFlags flags =
      vk::FormatFeatureFlagBits::eSampledImageFilterLinear | vk::FormatFeatureFlagBits::eBlitSrc;
    EXPECT_FALSE(Kataglyphis::supportsMipmapGeneration(flags));
}

TEST(FormatHelperUnit, EmptyFlagsFail)
{ EXPECT_FALSE(Kataglyphis::supportsMipmapGeneration(vk::FormatFeatureFlags{})); }

TEST(FormatHelperUnit, CombinedDepthStencilFormatsReportStencil)
{
    EXPECT_TRUE(Kataglyphis::formatHasStencil(vk::Format::eD32SfloatS8Uint));
    EXPECT_TRUE(Kataglyphis::formatHasStencil(vk::Format::eD24UnormS8Uint));
    EXPECT_TRUE(Kataglyphis::formatHasStencil(vk::Format::eD16UnormS8Uint));
}

TEST(FormatHelperUnit, DepthOnlyFormatsDoNotReportStencil)
{
    EXPECT_FALSE(Kataglyphis::formatHasStencil(vk::Format::eD32Sfloat));
    EXPECT_FALSE(Kataglyphis::formatHasStencil(vk::Format::eD16Unorm));
}

TEST(FormatHelperUnit, TransitionAspectAddsStencilOnlyForCombinedFormats)
{
    EXPECT_EQ(Kataglyphis::depthStencilTransitionAspect(vk::Format::eD32Sfloat), vk::ImageAspectFlagBits::eDepth);
    EXPECT_EQ(Kataglyphis::depthStencilTransitionAspect(vk::Format::eD32SfloatS8Uint),
      vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil);
}

TEST(FormatHelperUnit, ThePreferredDepthFormatIsStencilFree)
{
    // chooseDepthFormat's first choice, so the stencil aspect only matters for the combined fallbacks.
    EXPECT_FALSE(Kataglyphis::formatHasStencil(vk::Format::eD32Sfloat));
}

TEST(FormatHelperUnit, CaptureOnlyAcceptsEightBitFourChannelFormats)
{
    EXPECT_TRUE(Kataglyphis::isCapturableSwapchainFormat(vk::Format::eR8G8B8A8Unorm));
    EXPECT_TRUE(Kataglyphis::isCapturableSwapchainFormat(vk::Format::eB8G8R8A8Srgb));
    EXPECT_FALSE(Kataglyphis::isCapturableSwapchainFormat(vk::Format::eA2B10G10R10UnormPack32));
    EXPECT_FALSE(Kataglyphis::isCapturableSwapchainFormat(vk::Format::eR16G16B16A16Sfloat));
}

// The HDR readback copies the RGBA16F target at 8 bytes a texel; an unknown format must copy nothing.
TEST(FormatHelperUnit, CapturedTexelSizeCoversTheSwapchainAndTheHdrTarget)
{
    EXPECT_EQ(Kataglyphis::capturedTexelBytes(vk::Format::eB8G8R8A8Unorm), 4U);
    EXPECT_EQ(Kataglyphis::capturedTexelBytes(vk::Format::eR8G8B8A8Srgb), 4U);
    EXPECT_EQ(Kataglyphis::capturedTexelBytes(vk::Format::eR16G16B16A16Sfloat), 8U);
    EXPECT_EQ(Kataglyphis::capturedTexelBytes(vk::Format::eA2B10G10R10UnormPack32), 0U);
}

TEST(FormatHelperUnit, BgraCaptureFormatsAreExactlyTheBFirstOnes)
{
    EXPECT_TRUE(Kataglyphis::capturedFormatIsBgra(vk::Format::eB8G8R8A8Unorm));
    EXPECT_TRUE(Kataglyphis::capturedFormatIsBgra(vk::Format::eB8G8R8A8Srgb));
    EXPECT_TRUE(Kataglyphis::capturedFormatIsBgra(vk::Format::eB8G8R8A8Snorm));
    EXPECT_TRUE(Kataglyphis::capturedFormatIsBgra(vk::Format::eB8G8R8A8Uint));
    EXPECT_FALSE(Kataglyphis::capturedFormatIsBgra(vk::Format::eR8G8B8A8Unorm));
    EXPECT_FALSE(Kataglyphis::capturedFormatIsBgra(vk::Format::eR8G8B8A8Srgb));
    EXPECT_FALSE(Kataglyphis::capturedFormatIsBgra(vk::Format::eR8G8B8A8Snorm));
    EXPECT_FALSE(Kataglyphis::capturedFormatIsBgra(vk::Format::eR8G8B8A8Uint));
}

}// namespace
