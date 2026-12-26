// The reflections' two pyramids are as large as render_core's reflections.rs makes them.

#include <gtest/gtest.h>

#include "renderer/ReflectionLevels.hpp"

namespace {

using Kataglyphis::VulkanRendererInternals::levelExtent;
using Kataglyphis::VulkanRendererInternals::litLevelsShape;
using Kataglyphis::VulkanRendererInternals::nearestDepthsShape;
using Kataglyphis::VulkanRendererInternals::PyramidShape;

}// namespace

TEST(ReflectionLevelsUnit, TheNearestDepthsHalveThePictureDownToOneTexel)
{
    EXPECT_EQ(nearestDepthsShape({ 1920, 1080 }), (PyramidShape{ { 960, 540 }, 10 }));
    // An odd picture's last row and column join the texel before them.
    EXPECT_EQ(nearestDepthsShape({ 1921, 1081 }), (PyramidShape{ { 960, 540 }, 10 }));
    EXPECT_EQ(nearestDepthsShape({ 3, 1 }), (PyramidShape{ { 1, 1 }, 1 }));
    EXPECT_EQ(nearestDepthsShape({ 1, 1 }), (PyramidShape{ { 1, 1 }, 1 }));
}

TEST(ReflectionLevelsUnit, TheLitLevelsStartAtThePictureAndStopAtSeven)
{
    EXPECT_EQ(litLevelsShape({ 1920, 1080 }), (PyramidShape{ { 1920, 1080 }, 7 }));
    EXPECT_EQ(litLevelsShape({ 17, 5 }), (PyramidShape{ { 17, 5 }, 5 }));
    EXPECT_EQ(litLevelsShape({ 1, 1 }), (PyramidShape{ { 1, 1 }, 1 }));
}

TEST(ReflectionLevelsUnit, NoLevelLosesASide)
{
    EXPECT_EQ(levelExtent({ 17, 5 }, 1), vk::Extent2D(8, 2));
    EXPECT_EQ(levelExtent({ 17, 5 }, 4), vk::Extent2D(1, 1));
}
