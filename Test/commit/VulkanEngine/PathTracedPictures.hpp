#pragma once

// What a switch does to a path-traced picture that keeps its mean. A file's last include, as it imports the engine.

#include "GoldenRenderHarness.hpp"

namespace Kataglyphis::TestSupport::GoldenRender {

// The mean of `frames` frames from its start.
inline std::vector<float> path_traced_from_the_start(EngineHarness &harness, int frames, uint32_t &width)
{
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.pathTracingRestartRequested = true;
    // The capture draws one frame more, which must not add to the mean.
    renderer_vars.pathTracingTargetSamples = frames * renderer_vars.pathTracingSamplesPerPixel;
    harness.render_frames(frames);
    uint32_t height = 0;
    return harness.capture_hdr_frame(width, height);
}

// One view with a switch on, then off, of as many samples.
struct PicturePair
{
    std::vector<float> with;
    std::vector<float> without;
    uint32_t width = 0;
};

// Leaves `on`, one of the harness's settings, switched on.
inline PicturePair with_and_without(EngineHarness &harness, bool &on, int frames)
{
    PicturePair pictures;
    on = true;
    pictures.with = path_traced_from_the_start(harness, frames, pictures.width);
    on = false;
    pictures.without = path_traced_from_the_start(harness, frames, pictures.width);
    on = true;
    return pictures;
}

inline double channel_mean(const std::vector<float> &rgba, std::size_t channel)
{
    double sum = 0.0;
    for (std::size_t i = channel; i < rgba.size(); i += 4U) { sum += double{ rgba[i] }; }
    return sum / static_cast<double>(std::max<std::size_t>(rgba.size() / 4U, 1U));
}

// One mean, to four standard errors by the pixels' own differences and a thousandth for the half floats.
inline void expect_one_mean(const PicturePair &pictures, double most)
{
    ASSERT_FALSE(pictures.with.empty());
    ASSERT_EQ(pictures.with.size(), pictures.without.size());
    ASSERT_NE(pictures.with, pictures.without) << "the switch changes nothing";
    const auto pixels = static_cast<double>(pictures.with.size() / 4U);
    for (std::size_t channel = 0; channel < 3U; ++channel) {
        const double level = channel_mean(pictures.without, channel);
        const double offset = channel_mean(pictures.with, channel) - level;
        double squares = 0.0;
        for (std::size_t i = channel; i < pictures.with.size(); i += 4U) {
            const double apart = double{ pictures.with[i] } - double{ pictures.without[i] } - offset;
            squares += apart * apart;
        }
        const double tolerance = 4.0 * std::sqrt(squares) / pixels + 1e-3 * level;
        GTEST_LOG_(INFO) << "channel " << channel << ": " << level << " with the switch off, " << offset
                         << " more with it on, to " << tolerance;
        EXPECT_LT(tolerance, most * level) << "the noise hides a wrong mean";
        EXPECT_LT(std::abs(offset), tolerance) << "the switch moves the mean of channel " << channel;
    }
}

// How far a pixel's red strays, from what its neighbour shows: all noise on a wall whose light changes slowly.
inline double wall_noise(const std::vector<float> &rgba, uint32_t width)
{
    double squares = 0.0;
    std::size_t pairs = 0;
    for (std::size_t pixel = 0; pixel + 1U < rgba.size() / 4U; ++pixel) {
        if (pixel % width + 1U == width) { continue; }
        const double step = double{ rgba[pixel * 4U] } - double{ rgba[(pixel + 1U) * 4U] };
        squares += step * step;
        ++pairs;
    }
    return std::sqrt(squares / (2.0 * static_cast<double>(std::max<std::size_t>(pairs, 1U))));
}

inline void expect_less_noise(const PicturePair &pictures, double gain)
{
    const double quiet = wall_noise(pictures.with, pictures.width);
    const double loud = wall_noise(pictures.without, pictures.width);
    GTEST_LOG_(INFO) << "a pixel strays " << quiet << " with the switch on, " << loud << " with it off";
    EXPECT_LT(quiet * gain, loud) << "the draws do not find the light";
}

}// namespace Kataglyphis::TestSupport::GoldenRender
