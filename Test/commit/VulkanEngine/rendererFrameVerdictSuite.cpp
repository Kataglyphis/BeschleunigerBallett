// compareRendererFrames speaks through this verdict, so its exit codes and lines are tested without a GPU or a PNG.

#include <gtest/gtest.h>

#include "RendererFrameVerdict.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Kataglyphis::Test::GoldenMetrics::FrameStructure;
using Kataglyphis::Test::RendererFrames::difference_image;
using Kataglyphis::Test::RendererFrames::grade_renderer_frames;
using Kataglyphis::Test::RendererFrames::kExitFailed;
using Kataglyphis::Test::RendererFrames::kExitNothingChecked;
using Kataglyphis::Test::RendererFrames::kExitPassed;
using Kataglyphis::Test::RendererFrames::kMaxDifferingShare;
using Kataglyphis::Test::RendererFrames::pixel_difference;
using Kataglyphis::Test::RendererFrames::PixelDifference;
using Kataglyphis::Test::RendererFrames::Verdict;

constexpr FrameStructure kStructured{ 100.0, 40.0, 0.9, 200U };
constexpr FrameStructure kFlatBlack{ 0.0, 0.0, 0.0, 1U };

bool has_line_starting(const Verdict &verdict, std::string_view prefix)
{
    return std::ranges::any_of(verdict.lines, [prefix](const std::string &line) { return line.starts_with(prefix); });
}

}// namespace

TEST(RendererFrameVerdict, PassesTwoStructuredFramesWithinTheRatio)
{
    FrameStructure brighter = kStructured;
    brighter.mean = 104.0;
    const Verdict verdict = grade_renderer_frames(kStructured, brighter);
    EXPECT_EQ(verdict.exit_code, kExitPassed);
    for (const std::string_view label : { "[C++]", "[Rust]" }) {
        EXPECT_TRUE(has_line_starting(verdict, std::string("OK   ") + std::string(label) + " Frame has structure"));
        EXPECT_TRUE(has_line_starting(verdict, std::string("OK   ") + std::string(label) + " Frame is well-lit"));
        EXPECT_TRUE(has_line_starting(verdict, std::string("OK   ") + std::string(label) + " Good luminance variety"));
    }
    EXPECT_TRUE(has_line_starting(verdict, "Mean luminance ratio (Rust/C++): 1.04"));
    EXPECT_TRUE(has_line_starting(verdict, "OK   Luminance ratio within tolerance."));
    EXPECT_EQ(verdict.lines.back(), "=== PIXEL COMPARISON PASSED ===");
}

TEST(RendererFrameVerdict, FailsEachRendererOnlyOnItsOwnChecks)
{
    const Verdict verdict = grade_renderer_frames(kStructured, kFlatBlack);
    EXPECT_EQ(verdict.exit_code, kExitFailed);
    EXPECT_FALSE(has_line_starting(verdict, "FAIL [C++]"));
    EXPECT_TRUE(has_line_starting(verdict, "FAIL [Rust] Frame is essentially uniform"));
    EXPECT_TRUE(has_line_starting(verdict, "FAIL [Rust] Frame is too dark"));
    EXPECT_TRUE(has_line_starting(verdict, "FAIL [Rust] Too few luminance buckets"));
    EXPECT_EQ(verdict.lines.back(), "=== PIXEL COMPARISON FAILED (exit code 1) ===");
}

// An empty run is never a pass: exit 2, as Compare-RendererPixels.ps1 has it.
TEST(RendererFrameVerdict, ChecksNothingWithoutAFrame)
{
    const Verdict verdict = grade_renderer_frames(std::nullopt, std::nullopt);
    EXPECT_EQ(verdict.exit_code, kExitNothingChecked);
    EXPECT_FALSE(has_line_starting(verdict, "=== PIXEL COMPARISON PASSED"));
    EXPECT_FALSE(has_line_starting(verdict, "=== Assertions"));
    EXPECT_EQ(verdict.lines.back(), "=== PIXEL COMPARISON: NOTHING CHECKED (exit code 2) ===");
}

TEST(RendererFrameVerdict, GradesALoneFrameWithoutTheRatio)
{
    const Verdict verdict = grade_renderer_frames(kStructured, std::nullopt);
    EXPECT_EQ(verdict.exit_code, kExitPassed);
    EXPECT_TRUE(has_line_starting(verdict, "Rust frame not available."));
    EXPECT_FALSE(has_line_starting(verdict, "=== Cross-Renderer Comparison"));

    const Verdict rust_alone = grade_renderer_frames(std::nullopt, kFlatBlack);
    EXPECT_EQ(rust_alone.exit_code, kExitFailed);
    EXPECT_TRUE(has_line_starting(rust_alone, "C++ frame not available."));
}

TEST(RendererFrameVerdict, FailsAMeanRatioOutsideItsRange)
{
    FrameStructure dim = kStructured;
    dim.mean = 20.0;
    const Verdict verdict = grade_renderer_frames(dim, kStructured);
    EXPECT_EQ(verdict.exit_code, kExitFailed);
    EXPECT_TRUE(has_line_starting(verdict, "FAIL Luminance ratio 5.00 out of expected range [0.9, 1.1]."));
    EXPECT_FALSE(has_line_starting(verdict, "FAIL [C++]"));
    EXPECT_FALSE(has_line_starting(verdict, "FAIL [Rust]"));
}

// The means of a frame and its mirror image agree; only the pixels tell them apart.
TEST(RendererFrameVerdict, PixelsFailTwoFramesWhoseMeansAgree)
{
    const std::vector<uint8_t> left{ 200, 200, 200, 255, 0, 0, 0, 255 };
    const std::vector<uint8_t> right{ 0, 0, 0, 255, 200, 200, 200, 255 };
    const std::optional<PixelDifference> swapped = pixel_difference(left, right);
    ASSERT_TRUE(swapped.has_value());
    EXPECT_NEAR(swapped->mean, 200.0, 1e-9);
    EXPECT_EQ(swapped->share, 1.0);
    const Verdict verdict = grade_renderer_frames(kStructured, kStructured, swapped);
    EXPECT_EQ(verdict.exit_code, kExitFailed);
    EXPECT_TRUE(has_line_starting(verdict, "OK   Luminance ratio within tolerance."));
    EXPECT_TRUE(has_line_starting(verdict, "FAIL Pixels off by over 24 levels: 100.00%"));

    const std::optional<PixelDifference> same = pixel_difference(left, left);
    ASSERT_TRUE(same.has_value());
    EXPECT_EQ(same->share, 0.0);
    EXPECT_EQ(grade_renderer_frames(kStructured, kStructured, same).exit_code, kExitPassed);
    EXPECT_EQ(grade_renderer_frames(kStructured, kStructured, PixelDifference{ 1.0, kMaxDifferingShare }).exit_code,
      kExitPassed)
      << "the limit itself holds";
}

TEST(RendererFrameVerdict, PixelsOfTwoSizesAreNotCompared)
{
    EXPECT_FALSE(pixel_difference(std::vector<uint8_t>(8, 0U), std::vector<uint8_t>(16, 0U)).has_value());
    EXPECT_FALSE(pixel_difference({}, {}).has_value());
}

TEST(RendererFrameVerdict, DifferenceImageIsRedWhereRustIsBrighter)
{
    const std::vector<uint8_t> dark{ 0, 0, 0, 255 };
    const std::vector<uint8_t> bright{ 40, 40, 40, 255 };
    EXPECT_EQ(difference_image(dark, bright), (std::vector<uint8_t>{ 160, 0, 0, 255 }));
    EXPECT_EQ(difference_image(bright, dark), (std::vector<uint8_t>{ 5, 5, 160, 255 }));
    EXPECT_EQ(difference_image(bright, bright), (std::vector<uint8_t>{ 5, 5, 5, 255 }));
}
