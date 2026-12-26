// Goldens: exposure, auto exposure, bloom, SSAO and temporal AA, each graded against the frame's own radiance.

#include <functional>
#include <iterator>
#include <map>
#include <utility>

#include "ScopedTempDir.hpp"
#include "common/SrgbConversion.hpp"
#include "renderer/ColorTableFile.hpp"

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::Test::GoldenMetrics::post_display_level;
using Kataglyphis::Test::GoldenMetrics::post_linear_level;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxAutoExposureSpeed;

namespace {

// The app's clock advances a tenth of a second per frame, so the adaptation moves as it would at 10 Hz.
constexpr double kFrameSeconds = 0.1;
// histogram.slang's luminance range and key (OxidANT's exposure.slang).
constexpr double kMinLogLuminance = -10.0;
constexpr double kMaxLogLuminance = 4.0;
constexpr double kExposureKey = 0.18;

// One frame with the exposure state copied out: [adapted EV, target EV].
std::array<float, 2> render_frame_reading_exposure(EngineHarness &harness, double advanceSeconds)
{
    harness.renderer->requestExposureCapture();
    harness.settings.time_seconds += advanceSeconds;
    harness.render_frame();
    const std::optional<std::array<float, 2>> state = harness.renderer->takeCapturedExposure();
    EXPECT_TRUE(state.has_value()) << "the frame copied no exposure state out";
    return state.value_or(std::array{ std::nanf(""), std::nanf("") });
}

// The reduce's target without its bins: log2(key) less the non-black pixels' mean log2 luminance, clamped to its range.
double log_average_target_ev(const std::vector<float> &hdr)
{
    double log_sum = 0.0;
    std::size_t counted = 0;
    for (std::size_t i = 0; i + 3U < hdr.size(); i += 4U) {
        const double luminance = 0.2126 * static_cast<double>(hdr[i]) + 0.7152 * static_cast<double>(hdr[i + 1U])
                                 + 0.0722 * static_cast<double>(hdr[i + 2U]);
        if (!(luminance > 1e-6)) { continue; }
        log_sum += std::clamp(std::log2(luminance), kMinLogLuminance, kMaxLogLuminance);
        ++counted;
    }
    return counted == 0U ? 0.0 : std::log2(kExposureKey) - log_sum / static_cast<double>(counted);
}

// Sampled pixels whose largest channel misses post's encoding of hdr * 2^ev by more than `levels`.
struct Prediction
{
    std::size_t sampled = 0;
    std::size_t missed = 0;
    double worst = 0.0;
};

Prediction
  compare_with_exposed_hdr(const std::vector<uint8_t> &frame, const std::vector<float> &hdr, double ev, double levels)
{
    Prediction result;
    const double scale = std::exp2(ev);
    const std::size_t pixels = std::min(frame.size(), hdr.size()) / 4U;
    for (std::size_t pixel = 0; pixel < pixels; pixel += 3U) {
        double miss = 0.0;
        for (std::size_t c = 0; c < 3U; ++c) {
            const double predicted = post_display_level(static_cast<double>(hdr[pixel * 4U + c]) * scale);
            miss = std::max(miss, std::abs(static_cast<double>(frame[pixel * 4U + c]) - predicted));
        }
        ++result.sampled;
        result.worst = std::max(result.worst, miss);
        if (miss > levels) { ++result.missed; }
    }
    return result;
}

// Mean luminance of each `block` x `block` square, row by row: the picture two frames of one view share at any scale.
std::vector<double> block_luminance(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height, uint32_t block)
{
    std::vector<double> means;
    for (uint32_t by = 0; by + block <= height; by += block) {
        for (uint32_t bx = 0; bx + block <= width; bx += block) {
            double sum = 0.0;
            for (uint32_t y = by; y < by + block; ++y) {
                for (uint32_t x = bx; x < bx + block; ++x) {
                    sum += luminance_of(rgba, static_cast<size_t>(y) * width + x);
                }
            }
            means.push_back(sum / static_cast<double>(block * block));
        }
    }
    return means;
}

// Mean largest-channel change of each `block` x `block` square between two captures of one view, row by row.
std::vector<double> block_change(const std::vector<uint8_t> &a,
  const std::vector<uint8_t> &b,
  uint32_t width,
  uint32_t height,
  uint32_t block)
{
    std::vector<double> means;
    for (uint32_t by = 0; by + block <= height; by += block) {
        for (uint32_t bx = 0; bx + block <= width; bx += block) {
            double sum = 0.0;
            for (uint32_t y = by; y < by + block; ++y) {
                for (uint32_t x = bx; x < bx + block; ++x) {
                    sum += channel_delta(a, b, static_cast<size_t>(y) * width + x);
                }
            }
            means.push_back(sum / static_cast<double>(block * block));
        }
    }
    return means;
}

// Mean absolute difference of two equally long series.
double mean_difference(const std::vector<double> &a, const std::vector<double> &b)
{
    double difference = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) { difference += std::abs(a[i] - b[i]); }
    return a.empty() ? 0.0 : difference / static_cast<double>(a.size());
}

// Pearson's correlation of two equally long series; 0 when either is flat.
double correlation(const std::vector<double> &a, const std::vector<double> &b)
{
    const double n = static_cast<double>(a.size());
    const double mean_a = std::accumulate(a.begin(), a.end(), 0.0) / n;
    const double mean_b = std::accumulate(b.begin(), b.end(), 0.0) / n;
    double cross = 0.0;
    double var_a = 0.0;
    double var_b = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        cross += (a[i] - mean_a) * (b[i] - mean_b);
        var_a += (a[i] - mean_a) * (a[i] - mean_a);
        var_b += (b[i] - mean_b) * (b[i] - mean_b);
    }
    return var_a > 0.0 && var_b > 0.0 ? cross / std::sqrt(var_a * var_b) : 0.0;
}

double median(std::vector<double> values)
{
    if (values.empty()) { return std::nan(""); }
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2U);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

// The radiance ratio between two frames read off their levels, over pixels both show below the clip.
double median_radiance_ratio(const std::vector<uint8_t> &frame, const std::vector<uint8_t> &reference)
{
    std::vector<double> ratios;
    const std::size_t pixels = std::min(frame.size(), reference.size()) / 4U;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        bool usable = true;
        double frame_luminance = 0.0;
        double reference_luminance = 0.0;
        for (std::size_t c = 0; c < 3U; ++c) {
            const double level = frame[pixel * 4U + c];
            const double reference_level = reference[pixel * 4U + c];
            usable = usable && level >= 24.0 && level <= 240.0 && reference_level >= 24.0 && reference_level <= 240.0;
            const double weight = c == 0U ? 0.2126 : (c == 1U ? 0.7152 : 0.0722);
            frame_luminance += weight * post_linear_level(level);
            reference_luminance += weight * post_linear_level(reference_level);
        }
        if (usable && reference_luminance > 0.0) { ratios.push_back(frame_luminance / reference_luminance); }
    }
    EXPECT_GT(ratios.size(), pixels / 20U) << "too few pixels sit below the clip in both frames to compare";
    return median(std::move(ratios));
}

}// namespace

// Manual exposure multiplies the HDR radiance by 2^EV before ACES: each frame is post's encoding of its own radiance.
TEST(GoldenRender, ExposureScalesTheRadianceBeforeTheTonemap)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    auto &renderer_vars = harness.settings.renderer;
    // The cascades cost most of an llvmpipe frame (and a QEMU shard's), and nothing here grades them.
    harness.settings.scene.shadows_enabled = false;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    uint32_t hdr_width = 0;
    uint32_t hdr_height = 0;
    const std::vector<float> hdr = harness.capture_hdr_frame(hdr_width, hdr_height);
    ASSERT_FALSE(hdr.empty()) << "HDR capture returned no texels.";

    std::map<int, std::vector<uint8_t>> frames;
    for (const int ev : { 0, 1, -1 }) {
        renderer_vars.exposure_ev = static_cast<float>(ev);
        harness.render_frames(SETTLE_FRAMES);
        const std::array<float, 2> state = render_frame_reading_exposure(harness, 0.0);
        EXPECT_EQ(state[0], static_cast<float>(ev)) << "manual exposure wrote another adapted EV";
        EXPECT_EQ(state[1], static_cast<float>(ev)) << "manual exposure wrote another target EV";

        uint32_t width = 0;
        uint32_t height = 0;
        frames[ev] = harness.capture_frame(width, height);
        ASSERT_EQ(width, hdr_width);
        ASSERT_EQ(height, hdr_height);

        const Prediction prediction = compare_with_exposed_hdr(frames[ev], hdr, ev, 1.5);
        EXPECT_LE(prediction.missed * 1000U, prediction.sampled)
          << "EV " << ev << ": " << prediction.missed << " of " << prediction.sampled
          << " sampled pixels miss post's encoding of the exposed HDR radiance by more than 1.5 levels (worst "
          << prediction.worst << ")";
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost changing the exposure.";

    const double doubled = median_radiance_ratio(frames[1], frames[0]);
    const double halved = median_radiance_ratio(frames[-1], frames[0]);
    EXPECT_NEAR(doubled, 2.0, 0.1) << "EV +1 should double the radiance the frame shows";
    EXPECT_NEAR(halved, 0.5, 0.025) << "EV -1 should halve the radiance the frame shows";
}

// Auto exposure moves the EV towards the frame's log-average from a dark and a bright scene, then holds it.
TEST(GoldenRender, AutoExposureConvergesOnTheFramesLogAverageAndHolds)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    auto &renderer_vars = harness.settings.renderer;
    // Looking down onto the lit ground: from the golden view the photo sky's fixed radiance outweighs any Sun.
    harness.camera->set_camera_position(glm::vec3(0.0F, 8.0F, 12.0F));
    harness.camera->set_orientation(-90.0F, -45.0F);
    scene_vars.shadows_enabled = false;
    harness.render_frames(WARMUP_FRAMES);

    constexpr double kSpeed = 5.0;
    constexpr int kAdaptFrames = 25;
    // One frame of 0.1 s at rate 5 covers 1 - e^-0.5 of the distance, the reduce's framerate-independent step.
    const double first_step = 1.0 - std::exp(-kFrameSeconds * kSpeed);

    struct Lighting
    {
        const char *name;
        float radiance;
        float ambient;
        bool exposesUp;
    };
    for (const Lighting &lighting :
      { Lighting{ "dark", 0.05F, 0.02F, true }, Lighting{ "bright", 40.0F, 2.0F, false } }) {
        SCOPED_TRACE(lighting.name);
        scene_vars.directional_light_radiance = lighting.radiance;
        scene_vars.directional_light_ambient = lighting.ambient;
        // Manual writes [0, 0], which the adaptation then starts from.
        renderer_vars.auto_exposure = false;
        renderer_vars.exposure_ev = 0.0F;
        harness.render_frames(SETTLE_FRAMES);

        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(hdr.empty());
        const double expected_target = log_average_target_ev(hdr);

        renderer_vars.auto_exposure = true;
        renderer_vars.auto_exposure_speed = static_cast<float>(kSpeed);
        std::vector<std::array<float, 2>> states;
        for (int frame = 0; frame < kAdaptFrames; ++frame) {
            states.push_back(render_frame_reading_exposure(harness, kFrameSeconds));
        }
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost adapting the exposure.";

        const auto target = static_cast<double>(states.back()[1]);
        GTEST_LOG_(INFO) << lighting.name << ": target EV " << target << ", log-average " << expected_target;
        // The bins quantise each pixel's log2 luminance to its bin's centre, 14/62 EV wide.
        EXPECT_NEAR(target, expected_target, 0.25) << "the target is not the frame's log-average";
        if (lighting.exposesUp) {
            EXPECT_GT(target, 1.0) << "a dark scene must expose up";
        } else {
            EXPECT_LT(target, -1.0) << "a bright scene must expose down";
        }
        EXPECT_NEAR(static_cast<double>(states.front()[0]), first_step * target, 0.02 + 0.01 * std::abs(target))
          << "the first frame did not move 1 - e^(-dt speed) of the way from 0";

        double previous = 0.0;
        for (std::size_t frame = 0; frame < states.size(); ++frame) {
            const auto adapted = static_cast<double>(states[frame][0]);
            const double moved = (adapted - previous) * (target > 0.0 ? 1.0 : -1.0);
            EXPECT_GE(moved, -1e-4) << "frame " << frame << " moved away from the target";
            EXPECT_LE(std::abs(adapted), std::abs(target) + 1e-3) << "frame " << frame << " overshot the target";
            previous = adapted;
        }
        EXPECT_NEAR(static_cast<double>(states.back()[0]), target, 0.02)
          << "did not converge in " << kAdaptFrames << " frames";

        // A static scene holds what it converged on, and post shows its HDR radiance at that EV.
        const std::array<float, 2> held = render_frame_reading_exposure(harness, kFrameSeconds);
        EXPECT_NEAR(static_cast<double>(held[0]), static_cast<double>(states.back()[0]), 2e-3)
          << "the converged exposure kept moving";
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        const Prediction prediction = compare_with_exposed_hdr(frame, hdr, static_cast<double>(held[0]), 1.5);
        EXPECT_LE(prediction.missed * 1000U, prediction.sampled)
          << prediction.missed << " of " << prediction.sampled
          << " sampled pixels miss post's encoding of the HDR radiance at the adapted EV " << held[0] << " (worst "
          << prediction.worst << ")";
    }
}

// The editor's Adapted row shows the EV the reduce wrote, read back without a stall, and nothing once auto is off.
TEST(GoldenRender, EditorShowsTheAdaptedExposure)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    auto &renderer_vars = harness.settings.renderer;
    harness.camera->set_camera_position(glm::vec3(0.0F, 8.0F, 12.0F));
    harness.camera->set_orientation(-90.0F, -45.0F);
    scene_vars.shadows_enabled = false;
    scene_vars.directional_light_radiance = 40.0F;
    scene_vars.directional_light_ambient = 2.0F;
    harness.render_frames(WARMUP_FRAMES);

    renderer_vars.auto_exposure = true;
    renderer_vars.auto_exposure_speed = kMaxAutoExposureSpeed;
    // Each 0.1 s frame at rate 10 covers 1 - e^-1 of the way, so 30 leave no visible distance.
    for (int frame = 0; frame < 30; ++frame) { render_frame_reading_exposure(harness, kFrameSeconds); }
    const std::array<float, 2> held = render_frame_reading_exposure(harness, kFrameSeconds);
    ASSERT_LT(held[0], -1.0F) << "the bright scene did not expose down, so a stale manual 0 could pass";

    // The row reads the image's own copy after its fence: every image in flight must have finished one since.
    const uint32_t images = harness.renderer->swapChainImageCount();
    for (uint32_t frame = 0; frame <= images; ++frame) {
        harness.settings.time_seconds += kFrameSeconds;
        harness.render_frame();
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost adapting the exposure.";
    ASSERT_TRUE(harness.feedback.exposureEv.has_value()) << "the renderer reported no exposure to the editor";
    EXPECT_NEAR(*harness.feedback.exposureEv, held[0], 2e-3F) << "the editor shows another EV than post applied";
    const std::string label = harness.gui->adaptedExposureLabel();
    ASSERT_FALSE(label.empty()) << "the Adapted row is empty with auto exposure on";
    EXPECT_NEAR(std::stod(label), static_cast<double>(held[0]), 0.006) << "the row reads " << label;
    EXPECT_NE(label.find(" EV"), std::string::npos) << "the row reads " << label;

    // Manual exposure: the renderer reports the manual EV, and the row has nothing adapted to show.
    renderer_vars.auto_exposure = false;
    renderer_vars.exposure_ev = 1.5F;
    for (uint32_t frame = 0; frame <= images; ++frame) { harness.render_frame(); }
    ASSERT_TRUE(harness.feedback.exposureEv.has_value());
    EXPECT_EQ(*harness.feedback.exposureEv, 1.5F) << "the manual EV did not reach the editor";
    EXPECT_EQ(harness.gui->adaptedExposureLabel(), "") << "auto exposure is off, yet the row shows an EV";
}

namespace {

// The bright pass's input as bloom.slang reads it: the half-resolution texel's 2x2 footprint, exposed, less 1.
std::vector<double> cpu_bright_pass(const std::vector<float> &hdr, uint32_t width, uint32_t height, double ev)
{
    const uint32_t half_width = std::max(width / 2U, 1U);
    const uint32_t half_height = std::max(height / 2U, 1U);
    const double scale = std::exp2(ev);
    std::vector<double> bright(static_cast<std::size_t>(half_width) * half_height * 3U, 0.0);
    for (uint32_t y = 0; y < half_height; ++y) {
        for (uint32_t x = 0; x < half_width; ++x) {
            for (std::size_t c = 0; c < 3U; ++c) {
                double sum = 0.0;
                for (uint32_t dy = 0; dy < 2U; ++dy) {
                    for (uint32_t dx = 0; dx < 2U; ++dx) {
                        const std::size_t pixel = static_cast<std::size_t>(2U * y + dy) * width + (2U * x + dx);
                        sum += static_cast<double>(hdr[pixel * 4U + c]);
                    }
                }
                bright[(static_cast<std::size_t>(y) * half_width + x) * 3U + c] =
                  std::max(0.25 * sum * scale - 1.0, 0.0);
            }
        }
    }
    return bright;
}

// bloom.slang's separable 9-tap Gaussian of the bright pass, horizontal then vertical, the edges clamped.
std::vector<double> cpu_blur(const std::vector<double> &bright, uint32_t width, uint32_t height)
{
    constexpr std::array<double, 5> kWeights = { 0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216 };
    const auto pass = [&](const std::vector<double> &source, int dx, int dy) {
        std::vector<double> result(source.size(), 0.0);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                for (int tap = -4; tap <= 4; ++tap) {
                    const auto sx = static_cast<uint32_t>(
                      std::clamp(static_cast<int64_t>(x) + tap * dx, int64_t{ 0 }, static_cast<int64_t>(width) - 1));
                    const auto sy = static_cast<uint32_t>(
                      std::clamp(static_cast<int64_t>(y) + tap * dy, int64_t{ 0 }, static_cast<int64_t>(height) - 1));
                    const double weight = kWeights[static_cast<std::size_t>(std::abs(tap))];
                    for (std::size_t c = 0; c < 3U; ++c) {
                        result[(static_cast<std::size_t>(y) * width + x) * 3U + c] +=
                          weight * source[(static_cast<std::size_t>(sy) * width + sx) * 3U + c];
                    }
                }
            }
        }
        return result;
    };
    return pass(pass(bright, 1, 0), 0, 1);
}

// post's bilinear read of the half-resolution bloom at a full-resolution pixel's centre, edges clamped.
double upsampled_bloom(const std::vector<float> &bloom,
  uint32_t half_width,
  uint32_t half_height,
  uint32_t x,
  uint32_t y,
  std::size_t c)
{
    const auto clamped = [](double v, uint32_t size) {
        return static_cast<uint32_t>(std::clamp(v, 0.0, static_cast<double>(size - 1U)));
    };
    const double u = (static_cast<double>(x) + 0.5) * 0.5 - 0.5;
    const double v = (static_cast<double>(y) + 0.5) * 0.5 - 0.5;
    const double u0 = std::floor(u);
    const double v0 = std::floor(v);
    const double fu = u - u0;
    const double fv = v - v0;
    const auto at = [&](double tu, double tv) {
        const std::size_t texel =
          static_cast<std::size_t>(clamped(tv, half_height)) * half_width + clamped(tu, half_width);
        return static_cast<double>(bloom[texel * 4U + c]);
    };
    return (1.0 - fv) * ((1.0 - fu) * at(u0, v0) + fu * at(u0 + 1.0, v0))
           + fv * ((1.0 - fu) * at(u0, v0 + 1.0) + fu * at(u0 + 1.0, v0 + 1.0));
}

}// namespace

// Bloom keeps the exposed radiance above 1, spreads it four half-resolution texels and loses none; post adds it.
TEST(GoldenRender, BloomSpreadsABrightCardsEnergyAndConservesIt)
{
    SKIP_WITHOUT_GPU();

    nlohmann::json glowing;
    glowing["pbrMetallicRoughness"] = { { "baseColorFactor", { 0.0, 0.0, 0.0, 1.0 } } };
    glowing["emissiveFactor"] = { 1.0, 1.0, 1.0 };
    glowing["extensions"]["KHR_materials_emissive_strength"] = { { "emissiveStrength", 6.0 } };
    glowing["doubleSided"] = true;
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_bloom_card.gltf", [&](auto &gltf) {
        make_card_scene(gltf, { glowing }, { { 0, nlohmann::json::object() } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_emissive_strength" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the glowing card";

    ScopedModelOverride card(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    // Only the card's emission lights the frame, on the navy at 0.04, which no exposure here lifts above 1.
    scene_vars.shadows_enabled = false;
    scene_vars.skybox_enabled = false;
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 0.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 15.0F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> unbloomed = harness.capture_frame(width, height);
    const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(hdr.empty());

    constexpr float kStrength = 0.6F;
    renderer_vars.bloom_strength = kStrength;
    harness.render_frames(SETTLE_FRAMES);
    uint32_t half_width = 0;
    uint32_t half_height = 0;
    const std::vector<float> bloom = harness.capture_bloom_frame(half_width, half_height);
    const std::vector<uint8_t> bloomed = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost blooming the card.";
    ASSERT_EQ(half_width, width / 2U);
    ASSERT_EQ(half_height, height / 2U);

    const std::vector<double> bright = cpu_bright_pass(hdr, width, height, 0.0);
    const std::vector<double> blurred = cpu_blur(bright, half_width, half_height);
    std::size_t blur_misses = 0;
    double kept = 0.0;
    double spread = 0.0;
    double outside = 0.0;
    double beyond = 0.0;
    std::size_t lit_texels = 0;
    constexpr int kRadius = 4;
    for (uint32_t y = 0; y < half_height; ++y) {
        for (uint32_t x = 0; x < half_width; ++x) {
            const std::size_t texel = static_cast<std::size_t>(y) * half_width + x;
            double near_source = 0.0;
            for (int dy = -kRadius; dy <= kRadius; ++dy) {
                for (int dx = -kRadius; dx <= kRadius; ++dx) {
                    const auto sx = static_cast<int64_t>(x) + dx;
                    const auto sy = static_cast<int64_t>(y) + dy;
                    if (sx < 0 || sy < 0 || sx >= half_width || sy >= half_height) { continue; }
                    near_source = std::max(near_source,
                      bright[(static_cast<std::size_t>(sy) * half_width + static_cast<std::size_t>(sx)) * 3U]);
                }
            }
            for (std::size_t c = 0; c < 3U; ++c) {
                const double source = bright[texel * 3U + c];
                const auto glow = static_cast<double>(bloom[texel * 4U + c]);
                const double expected = blurred[texel * 3U + c];
                // The half-float targets round each of the passes' sums to 11 bits.
                if (std::abs(glow - expected) > 0.01 + 0.004 * expected) { ++blur_misses; }
                kept += source;
                spread += glow;
                if (source <= 0.0) { outside += glow; }
                if (near_source <= 0.0) { beyond += glow; }
            }
            if (bright[texel * 3U] > 0.0) { ++lit_texels; }
        }
    }
    GTEST_LOG_(INFO) << "bright pass " << kept << ", bloom " << spread << ", outside the card " << outside << " over "
                     << lit_texels << " lit texels";
    ASSERT_GT(lit_texels, 200U) << "the card left too few texels above the threshold to measure";
    EXPECT_NEAR(spread / kept, 1.0, 0.02) << "the blur lost or added energy";
    EXPECT_EQ(blur_misses, 0U) << "bloom texels that are not the 9-tap Gaussian of the CPU bright pass";
    EXPECT_GT(outside / spread, 0.03) << "the blur did not spread energy beyond the card";
    EXPECT_EQ(beyond, 0.0) << "energy reached past the 9-tap kernel's four texels";

    // Post adds strength times the upsampled bloom to the exposed radiance; far from the card the frame is unchanged.
    std::size_t sampled = 0;
    std::size_t missed = 0;
    std::size_t far_changed = 0;
    double worst = 0.0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t pixel = static_cast<std::size_t>(y) * width + x;
            double miss = 0.0;
            double glow_here = 0.0;
            for (std::size_t c = 0; c < 3U; ++c) {
                const double glow = upsampled_bloom(bloom, half_width, half_height, x, y, c);
                glow_here = std::max(glow_here, glow);
                const double predicted =
                  post_display_level(static_cast<double>(hdr[pixel * 4U + c]) + static_cast<double>(kStrength) * glow);
                miss = std::max(miss, std::abs(static_cast<double>(bloomed[pixel * 4U + c]) - predicted));
            }
            ++sampled;
            worst = std::max(worst, miss);
            if (miss > 1.5) { ++missed; }
            if (glow_here == 0.0 && channel_delta(bloomed, unbloomed, pixel) != 0) { ++far_changed; }
        }
    }
    EXPECT_LE(missed * 1000U, sampled) << missed << " of " << sampled
                                       << " pixels miss post's encoding of the radiance plus the bloom (worst " << worst
                                       << ")";
    EXPECT_EQ(far_changed, 0U) << "pixels the bloom does not reach changed with it";

    // The clouds composite before the threshold, and a traced frame blooms too; sync validation watches both.
    scene_vars.clouds_enabled = true;
    harness.render_frames(SETTLE_FRAMES);
    if (harness.renderer->tracesRays()) {
        renderer_vars.pathTracing = true;
        renderer_vars.pathTracingSamplesPerPixel = 1;
        renderer_vars.pathTracingMaxBounces = 1;
        harness.render_frames(SETTLE_FRAMES);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost blooming clouds or a traced frame.";
}

// SSAO scales the ambient light only: the Sun alone renders the same with it, the sky alone darkens, on both paths.
TEST(GoldenRender, SsaoDarkensTheAmbientLightAndNeverTheDirectLight)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture = [&](float ssao) {
        renderer_vars.ssao_strength = ssao;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const char *name = path == RasterizationMode::Forward ? "forward" : "deferred";
        renderer_vars.rasterizationMode = path;

        // The Sun alone: no ambient term, so SSAO has nothing it may darken.
        scene_vars.directional_light_radiance = 5.0F;
        scene_vars.directional_light_ambient = 0.0F;
        const std::vector<uint8_t> sun_without = capture(0.0F);
        const std::vector<uint8_t> sun_with = capture(1.0F);
        ASSERT_FALSE(sun_without.empty());
        EXPECT_EQ(sun_with, sun_without) << name << ": SSAO changed a frame the Sun alone lights";

        // The sky alone, through the baked environment.
        scene_vars.directional_light_radiance = 0.0F;
        scene_vars.directional_light_ambient = 1.0F;
        const std::vector<uint8_t> sky_without = capture(0.0F);
        const std::vector<uint8_t> sky_with = capture(1.0F);
        ASSERT_EQ(sky_with.size(), sky_without.size());
        std::size_t darkened = 0;
        std::size_t brightened = 0;
        double removed = 0.0;
        const std::size_t pixels = sky_with.size() / 4U;
        for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
            const double delta = luminance_of(sky_without, pixel) - luminance_of(sky_with, pixel);
            removed += delta;
            if (delta >= 3.0) { ++darkened; }
            if (delta <= -1.0) { ++brightened; }
        }
        GTEST_LOG_(INFO) << name << ": SSAO darkened " << darkened << " of " << pixels
                         << " pixels by 3 levels or more, " << removed / static_cast<double>(pixels)
                         << " levels a pixel";
        // Measured on llvmpipe: 1.3 % on both paths, at the dinosaurs' feet and folds.
        EXPECT_GT(darkened * 200U, pixels) << name << ": SSAO darkened under 0.5 % of the frame's ambient light";
        EXPECT_EQ(brightened, 0U) << name << ": SSAO brightened pixels, which only darkening may do";
        EXPECT_FALSE(harness.renderer->hasDeviceLost()) << name;
    }
}

namespace {

// A parallelogram about `centre` with the sides `u` and `v`, facing their cross product.
struct Quad
{
    glm::vec3 centre;
    glm::vec3 u;
    glm::vec3 v;

    [[nodiscard]] glm::vec3 normal() const { return glm::normalize(glm::cross(u, v)); }

    // How far along `direction` a ray from `origin` meets it.
    [[nodiscard]] std::optional<float> hit(const glm::vec3 &origin, const glm::vec3 &direction) const
    {
        const glm::vec3 facing = normal();
        const float towards = glm::dot(direction, facing);
        if (std::abs(towards) < 1e-6F) { return std::nullopt; }
        const float distance = glm::dot(centre - origin, facing) / towards;
        const glm::vec3 at = origin + direction * distance - centre;
        const bool inside =
          std::abs(glm::dot(at, u)) <= 0.5F * glm::dot(u, u) && std::abs(glm::dot(at, v)) <= 0.5F * glm::dot(v, v);
        return distance > 1e-4F && inside ? std::optional(distance) : std::nullopt;
    }
};

// A floor, a wall and two cards further from both than an occluder reaches: before their corner, before the open wall.
constexpr std::size_t kFirstCard = 2;
constexpr std::array<Quad, 4> CORNER_SCENE = {
    Quad{ glm::vec3(0.0F, 0.0F, 0.0F), glm::vec3(8.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -8.0F) },
    Quad{ glm::vec3(0.0F, 1.5F, -1.0F), glm::vec3(8.0F, 0.0F, 0.0F), glm::vec3(0.0F, 3.0F, 0.0F) },
    Quad{ glm::vec3(0.3F, 1.13F, 1.0F), glm::vec3(0.5F, 0.0F, 0.0F), glm::vec3(0.0F, 0.5F, 0.0F) },
    Quad{ glm::vec3(-0.65F, 1.65F, 0.2F), glm::vec3(0.5F, 0.0F, 0.0F), glm::vec3(0.0F, 0.5F, 0.0F) },
};

struct QuadHit
{
    std::size_t quad = 0;
    float distance = std::numeric_limits<float>::max();
};

std::optional<QuadHit> nearest_quad(const glm::vec3 &origin, const glm::vec3 &direction)
{
    QuadHit nearest;
    for (std::size_t quad = 0; quad < CORNER_SCENE.size(); ++quad) {
        const std::optional<float> distance = CORNER_SCENE[quad].hit(origin, direction);
        if (distance && *distance < nearest.distance) { nearest = { quad, *distance }; }
    }
    return nearest.distance < std::numeric_limits<float>::max() ? std::optional(nearest) : std::nullopt;
}

// The cosine-weighted light of `sky` that rays find left at `point`; an occluder fades over the radius's last part.
float light_left(
  const glm::vec3 &point,
  const glm::vec3 &normal,
  float radius,
  const std::function<float(const glm::vec3 &)> &sky = [](const glm::vec3 &) { return 1.0F; })
{
    constexpr int kSide = 24;
    constexpr float kFalloff = 0.615F;
    const glm::vec3 across = glm::normalize(glm::cross(normal, glm::vec3(1.0F, 0.0F, 0.0F)));
    const glm::vec3 along = glm::cross(normal, across);
    float light = 0.0F;
    for (int ray = 0; ray < kSide * kSide; ++ray) {
        const float share = (static_cast<float>(ray % kSide) + 0.5F) / static_cast<float>(kSide);
        const float turn = (static_cast<float>(ray / kSide) + 0.5F) / static_cast<float>(kSide);
        const float angle = turn * 2.0F * std::numbers::pi_v<float>;
        const glm::vec3 flat = across * std::cos(angle) + along * std::sin(angle);
        const glm::vec3 way = flat * std::sqrt(share) + normal * std::sqrt(1.0F - share);
        const std::optional<QuadHit> hit = nearest_quad(point, way);
        const float hidden = hit ? std::clamp((radius - hit->distance) / (radius * kFalloff), 0.0F, 1.0F) : 0.0F;
        light += (1.0F - hidden) * sky(way);
    }
    return light / static_cast<float>(kSide * kSide);
}

// A pixel's quad and the point on it.
struct SeenPoint
{
    std::size_t pixel = 0;
    std::size_t quad = CORNER_SCENE.size();
    glm::vec3 point{ 0.0F };

    // How far the other of the floor and the wall is.
    [[nodiscard]] float apart() const { return std::max(point.y, point.z + 1.0F); }
};

// What the camera sees of the corner scene, without the pixels that a rasteriser may give to either side of an edge.
std::vector<SeenPoint> seen_points(EngineHarness &harness, uint32_t width, uint32_t height)
{
    const glm::mat4 to_world = harness_inverse_view_projection(harness, width, height);
    const glm::vec3 eye = harness.camera->get_camera_position();
    const auto seen_at = [&](std::size_t pixel, const glm::vec2 &within) {
        const glm::vec2 at((static_cast<float>(pixel % width) + within.x) / static_cast<float>(width),
          (static_cast<float>(pixel / width) + within.y) / static_cast<float>(height));
        const glm::vec4 far_point = to_world * glm::vec4(at * 2.0F - 1.0F, FAR_DEPTH, 1.0F);
        const glm::vec3 direction = glm::normalize(glm::vec3(far_point) / far_point.w - eye);
        const std::optional<QuadHit> hit = nearest_quad(eye, direction);
        return hit ? SeenPoint{ pixel, hit->quad, eye + direction * hit->distance } : SeenPoint{ .pixel = pixel };
    };
    std::vector<SeenPoint> centres;
    centres.reserve(static_cast<std::size_t>(width) * height);
    for (std::size_t pixel = 0; pixel < centres.capacity(); ++pixel) {
        centres.push_back(seen_at(pixel, glm::vec2(0.5F)));
    }
    // Only beside a pixel that shows another quad can an edge run through a centre.
    const auto beside_another = [&](const SeenPoint &centre) {
        const std::size_t column = centre.pixel % width;
        const std::size_t row = centre.pixel / width;
        if (column == 0U || row == 0U || column + 1U == width || row + 1U == height) { return true; }
        const std::array<std::size_t, 4> about = {
            centre.pixel - 1U, centre.pixel + 1U, centre.pixel - width, centre.pixel + width
        };
        return std::ranges::any_of(about, [&](std::size_t pixel) { return centres[pixel].quad != centre.quad; });
    };
    const auto on_an_edge = [&](const SeenPoint &centre) {
        constexpr std::array<glm::vec2, 4> kAbout = {
            glm::vec2(0.49F, 0.49F), glm::vec2(0.51F, 0.49F), glm::vec2(0.49F, 0.51F), glm::vec2(0.51F, 0.51F)
        };
        return std::ranges::any_of(
          kAbout, [&](const glm::vec2 &within) { return seen_at(centre.pixel, within).quad != centre.quad; });
    };
    std::vector<SeenPoint> seen;
    std::ranges::copy_if(centres, std::back_inserter(seen), [&](const SeenPoint &centre) {
        return centre.quad < CORNER_SCENE.size() && !(beside_another(centre) && on_an_edge(centre));
    });
    return seen;
}

// CORNER_SCENE in white, rough dielectric cards.
std::optional<GltfVariant> write_corner_scene()
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_corner.gltf", [](auto &gltf) {
        const nlohmann::json white = {
            { "pbrMetallicRoughness",
              { { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } },
                { "metallicFactor", 0.0 },
                { "roughnessFactor", 1.0 } } },
        };
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes;
        for (const Quad &quad : CORNER_SCENE) { nodes.emplace_back(0U, card_node(quad.centre, quad.u, quad.v)); }
        make_card_scene(gltf, { white }, nodes);
    });
}

// A point near the corner and the light that rays find left there.
struct CornerPoint
{
    std::size_t pixel = 0;
    float light = 1.0F;
};

std::vector<CornerPoint> corner_points(const std::vector<SeenPoint> &seen, float radius)
{
    std::vector<CornerPoint> corner;
    for (const SeenPoint &at : seen) {
        if (at.quad >= kFirstCard || at.apart() >= 0.9F * radius || at.pixel % 47U != 0U) { continue; }
        corner.push_back({ at.pixel, light_left(at.point, CORNER_SCENE[at.quad].normal(), radius) });
    }
    return corner;
}

// How a frame's occlusion compares with the rays': over the corner's points, on the open ground and on the cards.
struct OcclusionAgreement
{
    std::size_t corner = 0;
    double rms = 0.0;
    double mean = 0.0;
    std::size_t open = 0;
    float open_darkest = 1.0F;
    std::size_t cards = 0;
    float cards_darkest = 1.0F;
};

// `with` and `without` are one view's radiance under the sky alone, so their quotient is the occlusion.
OcclusionAgreement compare_with_rays(const std::vector<float> &with,
  const std::vector<float> &without,
  const std::vector<SeenPoint> &seen,
  const std::vector<CornerPoint> &corner,
  float radius)
{
    const auto light_at = [&](std::size_t pixel) -> std::optional<float> {
        const float open_sky = without[pixel * 4U + 1U];
        return open_sky > 0.0F ? std::optional(with[pixel * 4U + 1U] / open_sky) : std::nullopt;
    };
    OcclusionAgreement result;
    for (const SeenPoint &at : seen) {
        const std::optional<float> light = light_at(at.pixel);
        // The blur carries the corner's darkness a few pixels past the radius.
        if (!light || (at.quad < kFirstCard && at.apart() <= 1.25F * radius)) { continue; }
        const bool card = at.quad >= kFirstCard;
        ++(card ? result.cards : result.open);
        float &darkest = card ? result.cards_darkest : result.open_darkest;
        darkest = std::min(darkest, *light);
    }
    double squares = 0.0;
    double sum = 0.0;
    for (const CornerPoint &at : corner) {
        const std::optional<float> light = light_at(at.pixel);
        if (!light) { continue; }
        const double off = static_cast<double>(*light) - static_cast<double>(at.light);
        ++result.corner;
        squares += off * off;
        sum += off;
    }
    const double count = static_cast<double>(std::max<std::size_t>(result.corner, 1U));
    result.rms = std::sqrt(squares / count);
    result.mean = sum / count;
    return result;
}

void expect_the_rays_light(const OcclusionAgreement &found, const std::string &name)
{
    GTEST_LOG_(INFO) << name << ": " << found.corner << " corner points stray " << found.rms << " (rms), " << found.mean
                     << " (mean); darkest of " << found.open << " open pixels " << found.open_darkest
                     << ", of the cards' " << found.cards << " " << found.cards_darkest;
    EXPECT_GT(found.corner, 200U) << name << ": the corner fills too little of the view";
    EXPECT_GT(std::min(found.open, found.cards), 1000U) << name << ": nothing open is in view";
    EXPECT_LT(found.rms, 0.08) << name;
    EXPECT_LT(std::abs(found.mean), 0.03) << name;
    EXPECT_GT(found.open_darkest, 0.95F) << name << ": open ground hides its own sky";
    EXPECT_GT(found.cards_darkest, 0.95F) << name << ": the corner's occlusion reaches over a card's edge";
}

}// namespace

// At either radius a corner keeps the light rays find there; open ground and the cards' last pixels keep all of theirs.
TEST(GoldenRender, SsaoLeavesACornerTheLightThatRaysFind)
{
    SKIP_WITHOUT_GPU();

    const auto corner = write_corner_scene();
    ASSERT_TRUE(corner.has_value()) << "could not write the corner scene";
    const std::string corner_path = corner->string();
    const ScopedModelOverride model_override(corner_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 1.0F;
    ASSERT_EQ(harness.feedback.visibility.meshes_total, CORNER_SCENE.size());
    const ScopedValidationErrorCounter validation_errors;

    struct View
    {
        const char *name;
        glm::vec3 eye;
        float pitch;
        // The docks shift the lens, which a depth's position and an occluder's direction must follow.
        bool docked;
    };
    const std::array<View, 3> views = {
        View{ "centred", glm::vec3(0.0F, 2.3F, 3.1F), -25.0F, false },
        View{ "docked", glm::vec3(0.0F, 2.3F, 3.1F), -25.0F, true },
        // The floor is a strip of a few pixels at the wall's foot, which even steps leap over.
        View{ "grazing", glm::vec3(0.0F, 0.35F, 3.1F), -4.0F, false },
    };
    constexpr std::array<float, 2> kRadii = { 0.6F, 0.3F };
    for (const View &view : views) {
        harness.gui->setOverlayVisible(view.docked);
        harness.camera->set_camera_position(view.eye);
        harness.camera->set_orientation(-90.0F, view.pitch);
        // One reference for both paths: casting its rays takes longer than drawing.
        std::vector<SeenPoint> seen;
        std::array<std::vector<CornerPoint>, kRadii.size()> corners;
        for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
            renderer_vars.rasterizationMode = path;
            uint32_t width = 0;
            uint32_t height = 0;
            const auto capture = [&](float strength, float radius) {
                renderer_vars.ssao_strength = strength;
                renderer_vars.ssao_radius = radius;
                harness.render_frames(SETTLE_FRAMES);
                return harness.capture_hdr_frame(width, height);
            };
            const std::vector<float> without = capture(0.0F, kRadii.front());
            ASSERT_EQ(without.size(), static_cast<std::size_t>(width) * height * 4U);
            if (seen.empty()) {
                seen = seen_points(harness, width, height);
                std::ranges::transform(
                  kRadii, corners.begin(), [&](float radius) { return corner_points(seen, radius); });
            }
            for (std::size_t at = 0; at < kRadii.size(); ++at) {
                const std::vector<float> with = capture(1.0F, kRadii[at]);
                ASSERT_FALSE(harness.renderer->hasDeviceLost());
                ASSERT_EQ(with.size(), without.size());
                expect_the_rays_light(compare_with_rays(with, without, seen, corners[at], kRadii[at]),
                  std::string(path == RasterizationMode::Forward ? "forward, " : "deferred, ") + view.name + ", radius "
                    + std::to_string(kRadii[at]));
            }
        }
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the occlusion logged a validation error";
}

// At a wall's foot the light comes from the open side; bent normals find it as rays do, the normal alone does not.
TEST(GoldenRender, BentNormalsTakeTheLightFromWhereTheSkyIsOpen)
{
    SKIP_WITHOUT_GPU();

    const auto corner = write_corner_scene();
    ASSERT_TRUE(corner.has_value()) << "could not write the corner scene";
    const std::string corner_path = corner->string();
    const ScopedModelOverride model_override(corner_path.c_str());
    constexpr float RADIUS = 0.6F;
    // Two skies as bright on average: one brighter towards +z, which the wall leaves open, one behind the wall.
    for (const float towards_z : { 0.9F, -0.9F }) {
        const auto slanted = [towards_z](const glm::vec3 &way) { return 0.5F + 0.5F * towards_z * way.z; };
        const TempSkybox sky(32, [&slanted](const glm::vec3 &way) {
            // A photo's level is display light; without blue no search takes the bright side for a sun.
            const auto light = static_cast<double>(slanted(way));
            const auto level = static_cast<unsigned char>(std::lround(post_display_level(light)));
            return SkyColour{ level, level, 0 };
        });
        ASSERT_TRUE(sky.written()) << "could not write the slanted skybox";
        const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the slanted faces did not load";
        auto &renderer_vars = harness.useForwardRaster();
        auto &scene_vars = harness.settings.scene;
        scene_vars.shadows_enabled = false;
        scene_vars.directional_light_radiance = 0.0F;
        scene_vars.directional_light_ambient = 1.0F;
        renderer_vars.ssao_strength = 1.0F;
        renderer_vars.ssao_radius = RADIUS;
        harness.camera->set_camera_position(glm::vec3(0.0F, 2.3F, 3.1F));
        harness.camera->set_orientation(-90.0F, -25.0F);
        const ScopedValidationErrorCounter validation_errors;
        harness.render_frames(WARMUP_FRAMES);
        for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
            renderer_vars.rasterizationMode = path;
            // Root mean square of how far the corner's light strays from the rays'.
            const auto strays = [&](bool bent) {
                renderer_vars.bent_normals = bent;
                harness.render_frames(SETTLE_FRAMES);
                uint32_t width = 0;
                uint32_t height = 0;
                const std::vector<float> light = harness.capture_hdr_frame(width, height);
                double squares = 0.0;
                std::size_t count = 0;
                for (const SeenPoint &at : seen_points(harness, width, height)) {
                    const bool near = at.apart() > 0.03F && at.apart() < 0.5F * RADIUS;
                    if (at.quad >= kFirstCard || !near || at.pixel % 23U != 0U) { continue; }
                    const float left = light_left(at.point, CORNER_SCENE[at.quad].normal(), RADIUS, slanted);
                    squares += std::pow(static_cast<double>(light[at.pixel * 4U + 1U] - left), 2.0);
                    ++count;
                }
                EXPECT_GT(count, 200U) << "the corner fills too little of the view";
                return std::sqrt(squares / static_cast<double>(std::max<std::size_t>(count, 1U)));
            };
            const double plain = strays(false);
            const double bent = strays(true);
            const char *name = path == RasterizationMode::Forward ? "forward" : "deferred";
            GTEST_LOG_(INFO) << name << ", a sky slanted by " << towards_z << ": the corner's light strays " << plain
                             << ", with bent normals " << bent;
            EXPECT_LT(bent, 0.6 * plain) << name << ", slanted by " << towards_z;
        }
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        EXPECT_EQ(validation_errors.errorCount(), 0) << "the bent normals logged a validation error";
    }
}

// Without SSAO there is no way to bend to, and rays tell how much of the sky is hidden and not where.
TEST(GoldenRender, BentNormalsChangeNothingWithoutSsaoOrUnderTracedAo)
{
    SKIP_WITHOUT_GPU();

    const auto corner = write_corner_scene();
    ASSERT_TRUE(corner.has_value()) << "could not write the corner scene";
    const std::string corner_path = corner->string();
    const ScopedModelOverride model_override(corner_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.render_scale = 0.5F;
    // They keep SSAO's passes under traced AO; without them no way is drawn that could leak.
    harness.settings.scene.shadows_enabled = true;
    harness.settings.scene.contact_shadow_length = 0.5F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 2.3F, 3.1F));
    harness.camera->set_orientation(-90.0F, -25.0F);
    harness.render_frames(WARMUP_FRAMES);
    const auto bending_changes = [&](float strength, bool traced) {
        const auto drawn = [&](bool bent) {
            renderer_vars.ssao_strength = strength;
            renderer_vars.bent_normals = bent;
            // Without a pick the rays' samples are dropped, so both pictures start at the first one.
            renderer_vars.traced_ao = false;
            harness.render_frames(SETTLE_FRAMES);
            renderer_vars.traced_ao = traced;
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            return harness.capture_hdr_frame(width, height);
        };
        const std::vector<float> plain = drawn(false);
        EXPECT_FALSE(plain.empty());
        return drawn(true) != plain;
    };
    EXPECT_TRUE(bending_changes(1.0F, false)) << "SSAO's bent normals do nothing here";
    EXPECT_FALSE(bending_changes(0.0F, false)) << "a frame without SSAO shows its switch";
    if (harness.renderer->supportsHardwareRaytracing()) {
        EXPECT_FALSE(bending_changes(1.0F, true)) << "bent normals reached the rays' occlusion";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Rays up to the radius darken the corner by the same measure, once their samples add up; half a scale keeps it quick.
TEST(GoldenRender, TracedAoLeavesACornerTheLightThatRaysFind)
{
    SKIP_WITHOUT_GPU();

    const auto corner = write_corner_scene();
    ASSERT_TRUE(corner.has_value()) << "could not write the corner scene";
    const std::string corner_path = corner->string();
    const ScopedModelOverride model_override(corner_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.render_scale = 0.5F;
    renderer_vars.traced_ao = true;
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 1.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 2.3F, 3.1F));
    harness.camera->set_orientation(-90.0F, -25.0F);
    const ScopedValidationErrorCounter validation_errors;

    // The docks shift the lens, which a depth's position must follow.
    for (const bool docked : { false, true }) {
        harness.gui->setOverlayVisible(docked);
        uint32_t width = 0;
        uint32_t height = 0;
        const auto capture = [&](float strength, float radius, int frames) {
            renderer_vars.ssao_strength = strength;
            renderer_vars.ssao_radius = radius;
            harness.render_frames(frames);
            return harness.capture_hdr_frame(width, height);
        };
        const std::vector<float> without = capture(0.0F, 0.6F, SETTLE_FRAMES);
        ASSERT_EQ(without.size(), static_cast<std::size_t>(width) * height * 4U);
        const std::vector<SeenPoint> seen = seen_points(harness, width, height);
        for (const float radius : { 0.6F, 0.3F }) {
            const std::vector<float> with = capture(1.0F, radius, 64);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            ASSERT_EQ(with.size(), without.size());
            expect_the_rays_light(compare_with_rays(with, without, seen, corner_points(seen, radius), radius),
              std::string("traced, ") + (docked ? "docked" : "centred") + ", radius " + std::to_string(radius));
        }
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the traced occlusion logged a validation error";
}

// The sun stands behind the wall and the maps end before it: the depth alone darkens the floor as far as the walk reaches.
TEST(GoldenRender, ContactShadowsDarkenTheFloorAtAWallsFootAndNoFurther)
{
    SKIP_WITHOUT_GPU();

    const auto corner = write_corner_scene();
    ASSERT_TRUE(corner.has_value()) << "could not write the corner scene";
    const std::string corner_path = corner->string();
    const ScopedModelOverride model_override(corner_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.ssao_strength = 0.0F;
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = true;
    scene_vars.cascaded_shadow_intensity = 1.0F;
    scene_vars.shadow_distance = 5.0F;
    scene_vars.directional_light_radiance = 3.0F;
    // The sky's light is no contact shadow's to take.
    scene_vars.directional_light_ambient = 0.0F;
    scene_vars.directional_light_direction[0] = 0.0F;
    scene_vars.directional_light_direction[1] = 1.0F;
    scene_vars.directional_light_direction[2] = -1.0F;
    scene_vars.camera_fov = 20.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 5.4F, 6.8F));
    harness.camera->set_orientation(-90.0F, -35.0F);
    harness.render_frames(WARMUP_FRAMES);
    const ScopedValidationErrorCounter validation_errors;

    constexpr float REACH = 0.6F;
    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const char *name = path == RasterizationMode::Forward ? "forward" : "deferred";
        renderer_vars.rasterizationMode = path;
        uint32_t width = 0;
        uint32_t height = 0;
        const auto capture = [&](float reach) {
            scene_vars.contact_shadow_length = reach;
            harness.render_frames(SETTLE_FRAMES);
            return harness.capture_hdr_frame(width, height);
        };
        const std::vector<float> open = capture(0.0F);
        const std::vector<float> shadowed = capture(REACH);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_EQ(open.size(), static_cast<std::size_t>(width) * height * 4U);
        ASSERT_EQ(shadowed.size(), open.size());

        std::size_t near_count = 0;
        std::size_t far_count = 0;
        float lightest_near = 0.0F;
        float darkest_far = 1.0F;
        for (const SeenPoint &seen : seen_points(harness, width, height)) {
            if (seen.quad != 0U) { continue; }
            const float kept = shadowed[seen.pixel * 4U] / open[seen.pixel * 4U];
            // The share of the walk after which its ray crosses the wall.
            const float crossing = (seen.point.z + 1.0F) * std::numbers::sqrt2_v<float> / REACH;
            if (crossing > 0.1F && crossing < 0.5F) {
                ++near_count;
                lightest_near = std::max(lightest_near, kept);
            } else if (crossing > 1.15F) {
                ++far_count;
                darkest_far = std::min(darkest_far, kept);
            }
        }
        GTEST_LOG_(INFO) << name << ": the lightest of " << near_count << " near pixels keeps " << lightest_near
                         << ", the darkest of " << far_count << " far ones " << darkest_far;
        ASSERT_GT(near_count, 300U) << name;
        ASSERT_GT(far_count, 300U) << name;
        EXPECT_LT(lightest_near, 0.05F) << name << ": the wall's foot stays lit";
        EXPECT_GT(darkest_far, 0.995F) << name << ": the walk darkens the open floor";
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the contact shadows logged a validation error";
}

namespace {

// A white floor of 4 by 4, alone or between walls 4 high that face it.
std::optional<GltfVariant> write_courtyard_scene(bool walled)
{
    return write_gltf_variant(
      EMISSIVE_CARD_MODEL, walled ? "kataglyphis_courtyard.gltf" : "kataglyphis_open_floor.gltf", [walled](auto &gltf) {
          const nlohmann::json grey = {
              { "pbrMetallicRoughness",
                { { "baseColorFactor", { 0.5, 0.5, 0.5, 1.0 } },
                  { "metallicFactor", 0.0 },
                  { "roughnessFactor", 1.0 } } },
          };
          // The card's front is towards cross(u, v), and its corners lie half of each away.
          const glm::vec3 up(0.0F, 4.0F, 0.0F);
          std::vector<std::pair<std::size_t, nlohmann::json>> nodes = {
              { 0U, card_node(glm::vec3(0.0F), glm::vec3(0.0F, 0.0F, 4.0F), glm::vec3(4.0F, 0.0F, 0.0F)) },
          };
          for (const glm::vec3 &inwards : { glm::vec3(1.0F, 0.0F, 0.0F),
                 glm::vec3(-1.0F, 0.0F, 0.0F),
                 glm::vec3(0.0F, 0.0F, 1.0F),
                 glm::vec3(0.0F, 0.0F, -1.0F) }) {
              if (!walled) { break; }
              const glm::vec3 along = glm::cross(glm::vec3(0.0F, 1.0F, 0.0F), inwards) * 4.0F;
              nodes.emplace_back(0U, card_node(glm::vec3(0.0F, 2.0F, 0.0F) - 2.0F * inwards, along, up));
          }
          make_card_scene(gltf, { grey }, nodes);
      });
}

// Draws until the scene's sky visibility is baked and bound.
bool render_until_the_sky_visibility_is_in(EngineHarness &harness)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (!harness.renderer->hasSkyVisibility()) {
        if (std::chrono::steady_clock::now() > deadline) { return false; }
        harness.render_frames(1);
    }
    return true;
}

}// namespace

// Straight down between the walls: the sky alone lights the floor, and only as far as the walls let it.
TEST(GoldenRender, TheSkyLightsACourtyardOnlyAsFarAsItsWallsLetIt)
{
    SKIP_WITHOUT_GPU();

    for (const bool walled : { true, false }) {
        const auto file = write_courtyard_scene(walled);
        ASSERT_TRUE(file.has_value()) << "could not write the scene";
        const std::string path = file->string();
        const ScopedModelOverride model_override(path.c_str());

        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        auto &renderer_vars = harness.useForwardRaster();
        auto &scene_vars = harness.settings.scene;
        scene_vars.shadows_enabled = false;
        scene_vars.directional_light_radiance = 0.0F;
        scene_vars.directional_light_ambient = 1.0F;
        scene_vars.camera_fov = 40.0F;
        harness.camera->set_camera_position(glm::vec3(0.0F, 3.0F, 0.0F));
        harness.camera->set_orientation(-90.0F, -89.0F);
        harness.render_frames(WARMUP_FRAMES);
        const ScopedValidationErrorCounter validation_errors;

        for (const RasterizationMode mode : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
            const std::string name = std::string(walled ? "walled, " : "open, ")
                                     + (mode == RasterizationMode::Forward ? "forward" : "deferred");
            renderer_vars.rasterizationMode = mode;
            uint32_t width = 0;
            uint32_t height = 0;
            const auto floor_light = [&](bool visibility) {
                scene_vars.sky_visibility_enabled = visibility;
                if (visibility && !render_until_the_sky_visibility_is_in(harness)) { return 0.0; }
                harness.render_frames(SETTLE_FRAMES);
                const std::vector<float> frame = harness.capture_hdr_frame(width, height);
                double sum = 0.0;
                for (std::size_t at = 1; at < frame.size(); at += 4U) { sum += static_cast<double>(frame[at]); }
                return frame.empty() ? 0.0 : sum / (static_cast<double>(frame.size()) / 4.0);
            };
            const double unhidden = floor_light(false);
            const double hidden = floor_light(true);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            GTEST_LOG_(INFO) << name << ": " << unhidden << " without the grid, " << hidden << " through it";
            ASSERT_GT(unhidden, 0.0) << name;
            ASSERT_GT(hidden, 0.0) << name << ": the bake never came in";
            if (walled) {
                EXPECT_LT(hidden, 0.75 * unhidden) << name << ": the walls hide nothing";
            } else {
                EXPECT_NEAR(hidden, unhidden, 0.03 * unhidden) << name << ": an open floor lost light";
            }
        }
        EXPECT_EQ(validation_errors.errorCount(), 0) << "the sky visibility logged a validation error";
    }
}

namespace {

constexpr float COPLANAR_DISTANCE = 3.0F;

// The green quad takes the red one's vertices: one depth, drawn second, both rough dielectrics the Sun lights.
std::optional<GltfVariant> write_coplanar_quads()
{
    return write_gltf_variant(TWO_PRIMITIVE_MODEL, "kataglyphis_coplanar_quads.gltf", [](auto &gltf) {
        gltf["meshes"][0]["primitives"][1]["attributes"]["POSITION"] = 0;
        gltf["meshes"][0]["primitives"][1]["indices"] = 1;
        for (auto &material : gltf["materials"]) {
            material["pbrMetallicRoughness"]["metallicFactor"] = 0.0;
            material["pbrMetallicRoughness"]["roughnessFactor"] = 1.0;
            material["doubleSided"] = true;
        }
    });
}

// The quads face the camera, lit by the Sun alone from behind it (the field points towards it).
GUIRendererSharedVars &face_the_sunlit_quads(EngineHarness &harness)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    renderer_vars.frustum_culling_enabled = false;
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    scene_vars.directional_light_ambient = 0.0F;
    scene_vars.directional_light_radiance = 5.0F;
    scene_vars.directional_light_direction[0] = 0.2F;
    scene_vars.directional_light_direction[1] = 0.3F;
    scene_vars.directional_light_direction[2] = 1.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, COPLANAR_DISTANCE));
    harness.camera->set_orientation(-90.0F, 0.0F);
    return renderer_vars;
}

// The mean colour of the quads' middle, a square well inside x in [-1, 0].
std::array<double, 3> quads_middle_colour(const std::vector<uint8_t> &frame, uint32_t width, uint32_t height)
{
    const uint32_t cx = card_column(-0.5F, COPLANAR_DISTANCE, width, height);
    const uint32_t cy = height / 2U;
    std::array<double, 3> mean{};
    for (uint32_t y = cy - 8U; y <= cy + 8U; ++y) {
        for (uint32_t x = cx - 8U; x <= cx + 8U; ++x) {
            const std::size_t pixel = static_cast<std::size_t>(y) * width + x;
            for (std::size_t c = 0; c < 3U; ++c) { mean[c] += frame[pixel * 4U + c] / 289.0; }
        }
    }
    return mean;
}

}// namespace

// A depth tie goes to the last draw with SSAO's prepass and without it, so the toggle never swaps a coplanar surface.
TEST(GoldenRender, SsaoKeepsTheForwardPassesPickBetweenCoplanarSurfaces)
{
    SKIP_WITHOUT_GPU();

    const auto coplanar = write_coplanar_quads();
    ASSERT_TRUE(coplanar.has_value()) << "could not write the coplanar quads";
    const std::string coplanar_path = coplanar->string();
    const ScopedModelOverride model_override(coplanar_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    // SSAO has no ambient light to darken under the Sun alone.
    auto &renderer_vars = face_the_sunlit_quads(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_EQ(harness.feedback.visibility.meshes_total, 2U) << "the quads did not load as two meshes";

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture = [&](float ssao) {
        renderer_vars.ssao_strength = ssao;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    const std::vector<uint8_t> without = capture(0.0F);
    const std::vector<uint8_t> with = capture(1.0F);
    ASSERT_FALSE(without.empty());
    ASSERT_EQ(with.size(), without.size());
    EXPECT_FALSE(harness.renderer->hasDeviceLost());

    for (const auto &[name, frame] : { std::pair{ "without SSAO", &without }, std::pair{ "with SSAO", &with } }) {
        const std::array<double, 3> mean = quads_middle_colour(*frame, width, height);
        GTEST_LOG_(INFO) << name << ": quads (" << mean[0] << ", " << mean[1] << ", " << mean[2] << ")";
        EXPECT_GT(mean[1], 2.0 * std::max(mean[0], mean[2])) << name << ": the later green quad does not cover the tie";
    }
    std::size_t changed = 0;
    for (std::size_t pixel = 0; pixel < with.size() / 4U; ++pixel) {
        if (channel_delta(with, without, pixel) != 0) { ++changed; }
    }
    EXPECT_EQ(changed, 0U) << "SSAO changed which coplanar quad covers " << changed << " pixels the Sun alone lights";
}

// The G-buffer pass tests depth as the forward pass does, so both raster paths give a depth tie to the last draw.
TEST(GoldenRender, DeferredAndForwardPickTheSameCoplanarSurface)
{
    SKIP_WITHOUT_GPU();

    const auto coplanar = write_coplanar_quads();
    ASSERT_TRUE(coplanar.has_value()) << "could not write the coplanar quads";
    const std::string coplanar_path = coplanar->string();
    const ScopedModelOverride model_override(coplanar_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_sunlit_quads(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_EQ(harness.feedback.visibility.meshes_total, 2U) << "the quads did not load as two meshes";

    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const char *name = path == RasterizationMode::Forward ? "forward" : "deferred";
        renderer_vars.rasterizationMode = path;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(frame.empty()) << name;
        EXPECT_FALSE(harness.renderer->hasDeviceLost()) << name;
        const std::array<double, 3> mean = quads_middle_colour(frame, width, height);
        GTEST_LOG_(INFO) << name << ": quads (" << mean[0] << ", " << mean[1] << ", " << mean[2] << ")";
        EXPECT_GT(mean[1], 2.0 * std::max(mean[0], mean[2])) << name << ": the later green quad does not cover the tie";
    }
}

// Two cards 4 m apart at 8 km, the nearer drawn first: a depth from 0 to 1 gives both one float, and the last wins.
TEST(GoldenRender, ANearerSurfaceFarAwayIsNoTie)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_far_cards.gltf", [](auto &gltf) {
        const auto paint = [](float red, float green) {
            return nlohmann::json{ { "pbrMetallicRoughness",
              { { "baseColorFactor", { red, green, 0.0F, 1.0F } },
                { "metallicFactor", 0.0 },
                { "roughnessFactor", 1.0 } } } };
        };
        const glm::vec3 across(6000.0F, 0.0F, 0.0F);
        const glm::vec3 up(0.0F, 6000.0F, 0.0F);
        make_card_scene(gltf,
          { paint(1.0F, 0.0F), paint(0.0F, 1.0F) },
          { { 0U, card_node(glm::vec3(0.0F), across, up) },
            { 1U, card_node(glm::vec3(0.0F, 0.0F, -4.0F), across, up) } });
    });
    ASSERT_TRUE(cards.has_value()) << "could not write the far cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_sunlit_quads(harness);
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 8000.0F));
    harness.camera->set_near_plane(0.32F);
    harness.camera->set_far_plane(16000.0F);
    ASSERT_EQ(harness.feedback.visibility.meshes_total, 2U) << "the cards did not load as two meshes";

    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        for (const float ssao : { 0.0F, 1.0F }) {
            const std::string name = std::string(path == RasterizationMode::Forward ? "forward" : "deferred")
                                     + (ssao > 0.0F ? " with SSAO" : "");
            renderer_vars.rasterizationMode = path;
            renderer_vars.ssao_strength = ssao;
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<uint8_t> frame = harness.capture_frame(width, height);
            ASSERT_FALSE(frame.empty()) << name;
            EXPECT_FALSE(harness.renderer->hasDeviceLost()) << name;
            const std::array<double, 3> mean = quads_middle_colour(frame, width, height);
            GTEST_LOG_(INFO) << name << ": cards (" << mean[0] << ", " << mean[1] << ", " << mean[2] << ")";
            EXPECT_GT(mean[0], 2.0 * std::max(mean[1], mean[2]))
              << name << ": the farther green card covers the nearer one";
        }
    }
}

// Post filters a half-scale scene and its clouds up to the output: the full-scale picture, softer, in every mode.
TEST(GoldenRender, HalfRenderScaleDrawsTheFullScalePictureInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    auto &renderer_vars = harness.useForwardRaster();
    // Both draw at half the scene extent, so a target left at the output's shows too.
    renderer_vars.bloom_strength = 0.6F;
    renderer_vars.ssao_strength = 0.7F;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture_at = [&](float scale) {
        renderer_vars.render_scale = scale;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    struct Mode
    {
        const char *name;
        RasterizationMode path;
        bool traced;
    };
    // 24-pixel squares: the half-scale frame's pixels are filtered, its picture is not moved or cropped.
    constexpr uint32_t kBlock = 24U;
    std::vector<Mode> modes = { { "forward", RasterizationMode::Forward, false },
        { "deferred", RasterizationMode::Deferred, false } };
    if (harness.renderer->tracesRays()) { modes.push_back({ "ray traced", RasterizationMode::Forward, true }); }
    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.path;
        renderer_vars.raytracing = mode.traced;
        const std::vector<uint8_t> full = capture_at(1.0F);
        ASSERT_FALSE(full.empty()) << mode.name;
        const uint32_t full_width = width;
        const uint32_t full_height = height;
        const std::vector<uint8_t> half = capture_at(0.5F);
        ASSERT_EQ(harness.renderer->sceneExtent(), (vk::Extent2D{ (full_width + 1U) / 2U, (full_height + 1U) / 2U }))
          << mode.name;
        ASSERT_EQ(width, full_width) << mode.name << ": the frame is the output's, not the scene's";
        ASSERT_EQ(height, full_height) << mode.name;
        ASSERT_EQ(half.size(), full.size()) << mode.name;

        EXPECT_GT(luminance_stddev(half), 5.0) << mode.name << ": the half-scale frame is flat";
        EXPECT_GT(distinct_luminance_buckets(half), 32U) << mode.name;
        EXPECT_NE(half, full) << mode.name << ": the scale changed nothing";

        const std::vector<double> full_blocks = block_luminance(full, width, height, kBlock);
        const std::vector<double> half_blocks = block_luminance(half, width, height, kBlock);
        const double difference = mean_difference(full_blocks, half_blocks);
        const double structure = correlation(full_blocks, half_blocks);
        GTEST_LOG_(INFO) << mode.name << ": squares differ by " << difference << " levels, correlation " << structure;
        EXPECT_LT(difference, 4.0) << mode.name << ": the half-scale picture is not the full-scale one";
        EXPECT_GT(structure, 0.97) << mode.name << ": the half-scale picture is moved, cropped or missing";
        EXPECT_FALSE(harness.renderer->hasDeviceLost()) << mode.name;
    }

    // The HDR target post reads is the scene's own size.
    renderer_vars.raytracing = false;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    renderer_vars.render_scale = 0.5F;
    harness.render_frames(SETTLE_FRAMES);
    uint32_t hdr_width = 0;
    uint32_t hdr_height = 0;
    const std::vector<float> hdr = harness.capture_hdr_frame(hdr_width, hdr_height);
    EXPECT_EQ((vk::Extent2D{ hdr_width, hdr_height }), harness.renderer->sceneExtent());
    EXPECT_EQ(hdr.size(), static_cast<std::size_t>(hdr_width) * hdr_height * 4U);

    // The clouds reach post through its sampler too: at half scale they change the frame where they do at full.
    auto &scene_vars = harness.settings.scene;
    scene_vars.skybox_enabled = false;
    scene_vars.cloud_coverage_threshold = 0.3F;
    // Behind the slab, where the half-resolution cloud golden puts them: cloud in the sky all around it.
    place_cloud_box(scene_vars, glm::vec3(0.0F, 9.0F, -20.0F), glm::vec3(40.0F, 6.0F, 4.0F), 1.0F);
    const auto cloud_change = [&](float scale) {
        scene_vars.clouds_enabled = false;
        const std::vector<uint8_t> off = capture_at(scale);
        scene_vars.clouds_enabled = true;
        const std::vector<uint8_t> on = capture_at(scale);
        EXPECT_EQ(on.size(), off.size());
        return on.size() == off.size() ? block_change(off, on, width, height, kBlock) : std::vector<double>{};
    };
    const std::vector<double> full_clouds = cloud_change(1.0F);
    const std::vector<double> half_clouds = cloud_change(0.5F);
    ASSERT_EQ(half_clouds.size(), full_clouds.size());
    const auto clouded = static_cast<std::size_t>(
      std::count_if(full_clouds.begin(), full_clouds.end(), [](double change) { return change > 5.0; }));
    const double cloud_difference = mean_difference(full_clouds, half_clouds);
    const double cloud_structure = correlation(full_clouds, half_clouds);
    GTEST_LOG_(INFO) << "clouds: " << clouded << " of " << full_clouds.size()
                     << " squares clouded, the change differs by " << cloud_difference << " levels, correlation "
                     << cloud_structure;
    ASSERT_GT(clouded, full_clouds.size() / 10U) << "the clouds change too little of the frame to judge";
    EXPECT_LT(cloud_difference, 4.0) << "the half-scale clouds are not the full-scale ones";
    EXPECT_GT(cloud_structure, 0.9) << "the half-scale clouds are moved, cropped or missing";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0) << "the scale changes raised validation errors";
}

namespace {

using Kataglyphis::Test::GoldenMetrics::tonemapped_display_levels;
using Kataglyphis::VulkanRendererInternals::FrontendShared::Tonemapper;

constexpr std::array<Tonemapper, 3> kTonemappers = { Tonemapper::Aces, Tonemapper::PbrNeutral, Tonemapper::Agx };

// The mean display level of the pixels of `frame` that `members` marks, per channel, and the widest spread around it.
struct CardLevel
{
    std::array<double, 3> mean{};
    double spread = 0.0;
};

CardLevel card_level(const std::vector<uint8_t> &frame, const std::vector<std::size_t> &members)
{
    CardLevel level;
    for (const std::size_t pixel : members) {
        for (std::size_t c = 0; c < 3U; ++c) { level.mean[c] += frame[pixel * 4U + c]; }
    }
    for (double &c : level.mean) { c /= static_cast<double>(std::max<std::size_t>(members.size(), 1U)); }
    for (const std::size_t pixel : members) {
        for (std::size_t c = 0; c < 3U; ++c) {
            level.spread = std::max(level.spread, std::abs(frame[pixel * 4U + c] - level.mean[c]));
        }
    }
    return level;
}

// The pixels whose HDR radiance is `radiance` in every channel, to within fp16's rounding.
std::vector<std::size_t> pixels_at(const std::vector<float> &hdr, float radiance)
{
    std::vector<std::size_t> found;
    for (std::size_t pixel = 0; pixel < hdr.size() / 4U; ++pixel) {
        bool match = true;
        for (std::size_t c = 0; c < 3U; ++c) {
            match = match && std::abs(hdr[pixel * 4U + c] - radiance) <= 1e-3F * radiance;
        }
        if (match) { found.push_back(pixel); }
    }
    return found;
}

}// namespace

// Grey cards through the EV range under each pick: a swapped pick or a broken curve leaves tonemappers.slang's ramp.
TEST(GoldenRender, EveryTonemapperRampsAGreyCardFromBlackToWhite)
{
    SKIP_WITHOUT_GPU();

    const auto unlit = [](double grey) {
        nlohmann::json material;
        material["pbrMetallicRoughness"] = { { "baseColorFactor", { grey, grey, grey, 1.0 } } };
        material["doubleSided"] = true;
        material["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
        return material;
    };
    constexpr double kWhite = 1.0;
    constexpr double kDark = 0.02;
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_tonemapper_cards.gltf", [&](auto &gltf) {
        make_card_scene(gltf,
          { unlit(kWhite), unlit(kDark) },
          { { 0, { { "translation", { -0.55, 0.0, 0.0 } }, { "scale", { 0.8, 0.8, 0.8 } } } },
            { 1, { { "translation", { 0.55, 0.0, 0.0 } }, { "scale", { 0.8, 0.8, 0.8 } } } } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the two cards";

    ScopedModelOverride cards(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    harness.settings.scene.shadows_enabled = false;
    harness.settings.scene.skybox_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 1.8F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(hdr.empty()) << "HDR capture returned no texels.";
    const std::vector<std::size_t> white = pixels_at(hdr, static_cast<float>(kWhite));
    const std::vector<std::size_t> dark = pixels_at(hdr, static_cast<float>(kDark));
    ASSERT_GT(white.size(), 10000U) << "the white card covers too little of the frame";
    ASSERT_GT(dark.size(), 10000U) << "the dark card covers too little of the frame";

    for (const Tonemapper tonemapper : kTonemappers) {
        renderer_vars.tonemapper = tonemapper;
        const auto pick = static_cast<std::uint32_t>(tonemapper);
        // (radiance, green level) of both cards at every EV, for the ramp.
        std::vector<std::pair<double, double>> ramp;
        std::map<int, double> white_by_ev;
        for (int ev = -4; ev <= 4; ++ev) {
            renderer_vars.exposure_ev = static_cast<float>(ev);
            harness.render_frames(SETTLE_FRAMES);
            const std::vector<uint8_t> frame = harness.capture_frame(width, height);
            ASSERT_EQ(frame.size(), hdr.size()) << "the frame and the HDR target differ in size";
            for (const auto &[members, grey] : { std::pair{ &white, kWhite }, std::pair{ &dark, kDark } }) {
                const double radiance = grey * std::exp2(ev);
                const CardLevel shown = card_level(frame, *members);
                const std::array<double, 3> predicted =
                  tonemapped_display_levels(pick, { radiance, radiance, radiance });
                EXPECT_LE(shown.spread, 1.0) << pick << " at " << radiance << ": an unlit card is not one level";
                for (std::size_t c = 0; c < 3U; ++c) {
                    EXPECT_NEAR(shown.mean[c], predicted[c], 1.5)
                      << "tonemapper " << pick << " shows radiance " << radiance << " off its curve in channel " << c;
                }
                EXPECT_NEAR(shown.mean[0], shown.mean[1], 1.0) << pick << " tints grey " << radiance;
                EXPECT_NEAR(shown.mean[1], shown.mean[2], 1.0) << pick << " tints grey " << radiance;
                ramp.emplace_back(radiance, shown.mean[1]);
                if (members == &white) { white_by_ev[ev] = shown.mean[1]; }
            }
        }
        std::sort(ramp.begin(), ramp.end());
        for (std::size_t i = 1; i < ramp.size(); ++i) {
            EXPECT_GE(ramp[i].second, ramp[i - 1U].second - 0.5)
              << pick << " darkens from radiance " << ramp[i - 1U].first << " to " << ramp[i].first;
        }
        EXPECT_LE(ramp.front().second, 3.0) << pick << " is not black at radiance " << ramp.front().first;
        EXPECT_GE(ramp.back().second, 253.0) << pick << " is not white at radiance " << ramp.back().first;
        for (int ev = -3; ev <= 0; ++ev) {
            EXPECT_GT(white_by_ev[ev], white_by_ev[ev - 1] + 5.0)
              << pick << " flattens the mid-tones at " << ev << " EV";
        }
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Every pixel's levels against the table's own function, as it is linear in each colour; then without a grade again.
TEST(GoldenRender, AColourTableGradesTheEncodedPicture)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    harness.settings.scene.shadows_enabled = false;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.feedback.gradesColors);
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> plain = harness.capture_frame(width, height);
    ASSERT_FALSE(plain.empty()) << "the capture returned no texels";

    const auto bent = [](const std::array<double, 3> &c) {
        return std::array<double, 3>{ 0.1 + 0.8 * c[2], 0.5 * c[1], 1.0 - c[0] };
    };
    Kataglyphis::LoadedColorTable table{ .ok = true, .size = 9, .texels = {}, .error = {} };
    for (uint32_t texel = 0; texel < table.size * table.size * table.size; ++texel) {
        const auto at = [&table](
                          uint32_t index) { return static_cast<double>(index % table.size) / (table.size - 1U); };
        const std::array<double, 3> shown =
          bent({ at(texel), at(texel / table.size), at(texel / (table.size * table.size)) });
        for (const double c : shown) { table.texels.push_back(static_cast<float>(c)); }
        table.texels.push_back(1.0F);
    }
    ASSERT_TRUE(harness.renderer->setColorTable(table));

    for (const float strength : { 1.0F, 0.5F }) {
        renderer_vars.color_table_strength = strength;
        harness.render_frames(SETTLE_FRAMES);
        EXPECT_TRUE(harness.feedback.gradesColors) << "the renderer does not tell the editor";
        const std::vector<uint8_t> graded = harness.capture_frame(width, height);
        ASSERT_EQ(graded.size(), plain.size());
        double furthest = 0.0;
        double moved = 0.0;
        for (std::size_t pixel = 0; pixel < plain.size() / 4U; ++pixel) {
            std::array<double, 3> before{};
            for (std::size_t c = 0; c < 3U; ++c) { before[c] = plain[pixel * 4U + c] / 255.0; }
            const std::array<double, 3> after = bent(before);
            for (std::size_t c = 0; c < 3U; ++c) {
                const double want = 255.0 * (before[c] + (after[c] - before[c]) * static_cast<double>(strength));
                const double got = graded[pixel * 4U + c];
                furthest = std::max(furthest, std::abs(got - want));
                moved += std::abs(got - 255.0 * before[c]);
            }
        }
        GTEST_LOG_(INFO) << "strength " << strength << ": at most " << furthest << " levels off, "
                         << moved / (static_cast<double>(plain.size()) * 0.75) << " moved on average";
        // Both captures round: half a level on this side, up to half on the other.
        EXPECT_LE(furthest, 1.5) << "strength " << strength;
        EXPECT_GT(moved / (static_cast<double>(plain.size()) * 0.75), 10.0) << "the table graded next to nothing";
    }
    renderer_vars.color_table_strength = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_EQ(harness.capture_frame(width, height), plain) << "no strength still grades";
    table.texels.pop_back();
    EXPECT_FALSE(harness.renderer->setColorTable(table)) << "a table too short for its size";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// F12's frame as an HDR surface gets it: the SDR one at paper white's nits up to the knee, brighter above it.
TEST(GoldenRender, AnHdrSurfaceShowsTheSameFrameWithRoomAboveWhite)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.exposure_ev = 1.0F;
    renderer_vars.hdr_paper_white = 200.0F;
    renderer_vars.hdr_peak = 1000.0F;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    for (const FxaaMode fxaa : { FxaaMode::Off, FxaaMode::Always }) {
        renderer_vars.fxaaMode = fxaa;
        harness.render_frames(SETTLE_FRAMES);
        // Both through F12's path, whose size is not the window's.
        const std::vector<uint8_t> sdr = harness.renderer->renderShotForTesting(false, width, height);
        uint32_t hdr_width = 0;
        uint32_t hdr_height = 0;
        const std::vector<uint8_t> raw = harness.renderer->renderShotForTesting(true, hdr_width, hdr_height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        const std::vector<std::string> &stages = harness.renderer->renderStageRegistry().lastRecorded();
        ASSERT_FALSE(stages.empty());
        EXPECT_EQ(stages.back(), "hdr_present");
        ASSERT_EQ(hdr_width, width);
        ASSERT_EQ(hdr_height, height);
        ASSERT_EQ(raw.size(), sdr.size() * 2U);

        std::size_t same = 0;
        std::size_t brighter = 0;
        double worst = 0.0;
        double highest = 0.0;
        for (std::size_t pixel = 0; pixel < sdr.size() / 4U; ++pixel) {
            std::array<double, 3> linear{};
            std::array<double, 3> shown{};
            for (std::size_t c = 0; c < 3U; ++c) {
                linear[c] = static_cast<double>(Kataglyphis::srgbChannelToLinear(sdr[pixel * 4U + c]));
                const std::size_t at = pixel * 8U + 2U * c;
                const auto half = static_cast<uint16_t>(raw[at] | (raw[at + 1U] << 8U));
                // scRGB's 1 is 80 nits, so paper white at 200 nits is 2.5.
                shown[c] = static_cast<double>(glm::unpackHalf1x16(half)) / 2.5;
            }
            const double peak = std::max({ linear[0], linear[1], linear[2] });
            const double hdr_peak = std::max({ shown[0], shown[1], shown[2] });
            highest = std::max(highest, hdr_peak);
            // FXAA blends across the knee, so only the unfiltered frame matches texel by texel.
            if (peak < 0.49 && fxaa == FxaaMode::Off) {
                ++same;
                for (std::size_t c = 0; c < 3U; ++c) { worst = std::max(worst, std::abs(linear[c] - shown[c])); }
            } else if (peak > 0.8 && hdr_peak > 1.05) {
                ++brighter;
            }
        }
        GTEST_LOG_(INFO) << same << " pixels below the knee, at most " << worst << " apart; " << brighter
                         << " highlights above paper white, the brightest at " << highest;
        if (fxaa == FxaaMode::Off) {
            EXPECT_GT(same, sdr.size() / 40U);
            EXPECT_LT(worst, 0.012) << "the picture below the knee is not the SDR one";
        }
        EXPECT_GT(brighter, 200U) << "nothing shows above paper white";
        EXPECT_LE(highest, 5.01) << "past the display's peak";
        harness.render_frames(1);
        EXPECT_EQ(harness.renderer->sceneTargetFootprint().hdrOutput.images, 0U) << "an SDR surface keeps HDR pictures";
    }
}

// The pick never moves the HDR target; on the sky's gradient dithered tile means track what rounding bands.
TEST(GoldenRender, DitherBreaksAGradientsBandsAndKeepsItsMean)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    harness.settings.scene.shadows_enabled = false;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(hdr.empty()) << "HDR capture returned no texels.";
    for (const Tonemapper tonemapper : { Tonemapper::PbrNeutral, Tonemapper::Agx }) {
        renderer_vars.tonemapper = tonemapper;
        harness.render_frames(SETTLE_FRAMES);
        EXPECT_EQ(harness.capture_hdr_frame(width, height), hdr)
          << "tonemapper " << static_cast<int>(tonemapper) << " changed the scene's radiance, the photo sky's included";
    }
    renderer_vars.tonemapper = Tonemapper::Aces;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> banded = harness.capture_frame(width, height);
    renderer_vars.dither = true;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> dithered = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(banded.size(), hdr.size());
    ASSERT_EQ(dithered.size(), hdr.size());

    std::vector<std::array<double, 3>> exact(hdr.size() / 4U);
    for (std::size_t pixel = 0; pixel < exact.size(); ++pixel) {
        exact[pixel] = tonemapped_display_levels(Kataglyphis::Test::GoldenMetrics::kTonemapperAces,
          { static_cast<double>(hdr[pixel * 4U]),
            static_cast<double>(hdr[pixel * 4U + 1U]),
            static_cast<double>(hdr[pixel * 4U + 2U]) });
    }
    // Tiles whose exact levels span under one level: where rounding draws a band instead of the gradient.
    std::size_t smooth_tiles = 0;
    double banded_error = 0.0;
    double dithered_error = 0.0;
    for (uint32_t ty = 0; ty + 8U <= height; ty += 8U) {
        for (uint32_t tx = 0; tx + 8U <= width; tx += 8U) {
            std::array<double, 3> low{ 255.0, 255.0, 255.0 };
            std::array<double, 3> high{ 0.0, 0.0, 0.0 };
            std::array<double, 3> want{};
            std::array<double, 3> plain{};
            std::array<double, 3> noisy{};
            for (uint32_t k = 0; k < 64U; ++k) {
                const std::size_t pixel = static_cast<std::size_t>(ty + k / 8U) * width + tx + k % 8U;
                for (std::size_t c = 0; c < 3U; ++c) {
                    low[c] = std::min(low[c], exact[pixel][c]);
                    high[c] = std::max(high[c], exact[pixel][c]);
                    want[c] += exact[pixel][c];
                    plain[c] += banded[pixel * 4U + c];
                    noisy[c] += dithered[pixel * 4U + c];
                }
            }
            bool smooth = true;
            for (std::size_t c = 0; c < 3U; ++c) {
                smooth = smooth && high[c] - low[c] < 1.0 && low[c] > 1.0 && high[c] < 254.0;
            }
            if (!smooth) { continue; }
            ++smooth_tiles;
            for (std::size_t c = 0; c < 3U; ++c) {
                banded_error += std::abs(plain[c] - want[c]) / 64.0;
                dithered_error += std::abs(noisy[c] - want[c]) / 64.0;
            }
        }
    }
    ASSERT_GT(smooth_tiles, 200U) << "the frame holds too few smooth tiles to show a band";
    banded_error /= static_cast<double>(smooth_tiles * 3U);
    dithered_error /= static_cast<double>(smooth_tiles * 3U);

    std::size_t moved = 0;
    int widest = 0;
    // Against the exact levels, away from the ends, where the target's clamp would bias any noise.
    double exact_sum = 0.0;
    double banded_sum = 0.0;
    double dithered_sum = 0.0;
    std::size_t unclipped = 0;
    for (std::size_t i = 0; i < banded.size(); ++i) {
        if (i % 4U == 3U) { continue; }
        const int step = std::abs(static_cast<int>(dithered[i]) - static_cast<int>(banded[i]));
        moved += step != 0 ? 1U : 0U;
        widest = std::max(widest, step);
        const double level = exact[i / 4U][i % 4U];
        if (level < 1.0 || level > 254.0) { continue; }
        exact_sum += level;
        banded_sum += banded[i];
        dithered_sum += dithered[i];
        ++unclipped;
    }
    ASSERT_GT(unclipped, banded.size() / 4U) << "too few channels sit between the clamps";
    const double banded_bias = (banded_sum - exact_sum) / static_cast<double>(unclipped);
    const double shift = (dithered_sum - exact_sum) / static_cast<double>(unclipped);
    GTEST_LOG_(INFO) << smooth_tiles << " smooth tiles: tile mean error banded " << banded_error << ", dithered "
                     << dithered_error << "; " << moved << " bytes moved, at most " << widest
                     << "; mean against the exact levels: banded " << banded_bias << ", dithered " << shift;

    EXPECT_GT(banded_error, 0.08) << "plain rounding shows no bands on the smooth tiles";
    EXPECT_LT(dithered_error, 0.3 * banded_error) << "the dither left the bands";
    EXPECT_LE(widest, 1) << "the dither moved a byte by more than one level";
    EXPECT_GT(moved, banded.size() / 16U) << "the dither moved almost nothing";
    EXPECT_LT(std::abs(shift), 0.02) << "the dither moved the frame's mean off the exact levels";
}

namespace {

// Two unlit cards as in temporal.rs, so each pixel's radiance is known: the near one's corner, six degrees off grid.
struct CardShades
{
    glm::dvec3 near_card;
    glm::dvec3 far_card;
};
constexpr CardShades CALM_SHADES{ glm::dvec3(0.9, 0.45, 0.2), glm::dvec3(0.1, 0.25, 0.5) };
// The near card fifteen times as bright as the far one: a mean that blends radiance lets it grow.
constexpr CardShades STARK_SHADES{ glm::dvec3(0.9, 0.7, 0.3), glm::dvec3(0.02, 0.05, 0.1) };
constexpr glm::vec3 NEAR_CORNER(0.15F, 0.4F, 0.0F);
constexpr glm::vec3 NEAR_ACROSS(9.0F, -0.9F, 0.0F);
constexpr glm::vec3 NEAR_UP(0.5F, 5.0F, 0.0F);
constexpr float NEAR_CARD_DISTANCE = 4.0F;

std::optional<GltfVariant> write_two_cards(const CardShades &shades = CALM_SHADES, bool with_camera = false)
{
    const char *const name = with_camera ? "kataglyphis_two_seen_cards.gltf" : "kataglyphis_two_cards.gltf";
    return write_gltf_variant(EMISSIVE_CARD_MODEL, name, [&shades, with_camera](auto &gltf) {
        const glm::vec3 near_centre = NEAR_CORNER - 0.5F * (NEAR_ACROSS + NEAR_UP);
        const glm::vec3 far_across(60.0F, 0.0F, 0.0F);
        const glm::vec3 far_up(0.0F, 40.0F, 0.0F);
        make_card_scene(gltf,
          { unlit_material(glm::dvec4(shades.near_card, 1.0)), unlit_material(glm::dvec4(shades.far_card, 1.0)) },
          { { 0U, card_node(near_centre, NEAR_ACROSS, NEAR_UP) },
            { 1U, card_node(glm::vec3(0.0F, 0.0F, -3.0F), far_across, far_up) } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        if (!with_camera) { return; }
        // Where face_the_two_cards looks from, so the load that brings the cards leaves the view as it is.
        nlohmann::json camera;
        camera["type"] = "perspective";
        camera["perspective"] = { { "yfov", glm::radians(45.0) }, { "znear", 0.1 } };
        gltf["cameras"] = nlohmann::json::array({ camera });
        nlohmann::json node;
        node["camera"] = 0;
        node["translation"] = { 0.0F, 0.0F, NEAR_CARD_DISTANCE };
        gltf["scenes"][0]["nodes"].push_back(gltf["nodes"].size());
        gltf["nodes"].push_back(node);
    });
}

// The cards head on, in a window small enough to draw the many frames of a mean.
GUIRendererSharedVars &face_the_two_cards(EngineHarness &harness)
{
    auto &renderer_vars = harness.useForwardRaster();
    harness.resize_window(WINDOW_WIDTH / 4, WINDOW_HEIGHT / 4);
    harness.settings.scene.shadows_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, NEAR_CARD_DISTANCE));
    harness.camera->set_orientation(-90.0F, 0.0F);
    return renderer_vars;
}

struct ResolvedMode
{
    const char *name;
    RasterizationMode path;
    bool traced;
    MsaaMode msaa = MsaaMode::Off;
};
constexpr std::array<ResolvedMode, 3> RESOLVED_MODES = {
    ResolvedMode{ "forward", RasterizationMode::Forward, false },
    ResolvedMode{ "deferred", RasterizationMode::Deferred, false },
    ResolvedMode{ "ray traced", RasterizationMode::Forward, true },
};
// Its samples lie beside a pixel's middle, which only the mean of a smaller scene takes into account.
constexpr ResolvedMode MULTISAMPLED_MODE{ "forward with MSAA", RasterizationMode::Forward, false, MsaaMode::Four };

// Settles in `mode` without temporal AA, then turns it on, so the next frame starts a mean. False where the device cannot.
bool start_a_mean(EngineHarness &harness, const ResolvedMode &mode)
{
    if (mode.traced && !harness.renderer->tracesRays()) { return false; }
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.temporal_aa = false;
    renderer_vars.rasterizationMode = mode.path;
    renderer_vars.raytracing = mode.traced;
    renderer_vars.msaaMode = mode.msaa;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.temporal_aa = true;
    return true;
}

// The fewest and the most frames a pixel's mean spans, which the resolved picture keeps in its alpha.
std::pair<float, float> frames_in_mean(const std::vector<float> &hdr)
{
    std::pair<float, float> span{ std::numeric_limits<float>::max(), 0.0F };
    for (std::size_t pixel = 0; pixel < hdr.size() / 4U; ++pixel) {
        span.first = std::min(span.first, hdr[pixel * 4U + 3U]);
        span.second = std::max(span.second, hdr[pixel * 4U + 3U]);
    }
    return span;
}

double cross_of(const glm::dvec2 &a, const glm::dvec2 &b) { return a.x * b.y - a.y * b.x; }

// Twice the area a polygon encloses, its sign the winding.
double doubled_area(std::span<const glm::dvec2> polygon)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        sum += cross_of(polygon[i], polygon[(i + 1U) % polygon.size()]);
    }
    return sum;
}

// The share of the unit pixel at `corner` that the convex `card` covers, by clipping the pixel's square to each side.
double covered_share(const glm::dvec2 &corner, const std::array<glm::dvec2, 4> &card)
{
    const double winding = doubled_area(card) < 0.0 ? -1.0 : 1.0;
    // How far inside a side a point lies, in pixels.
    const auto inside = [&](std::size_t side, const glm::dvec2 &point) {
        const glm::dvec2 along = card[(side + 1U) % card.size()] - card[side];
        return winding * cross_of(along, point - card[side]) / glm::length(along);
    };
    // Most pixels lie farther from every side than half their diagonal, so whole on one side of it.
    constexpr double kHalfDiagonal = 0.71;
    double nearest = std::numeric_limits<double>::max();
    for (std::size_t side = 0; side < card.size(); ++side) {
        nearest = std::min(nearest, inside(side, corner + glm::dvec2(0.5, 0.5)));
    }
    if (nearest > kHalfDiagonal) { return 1.0; }
    if (nearest < -kHalfDiagonal) { return 0.0; }

    std::vector<glm::dvec2> kept = {
        corner, corner + glm::dvec2(1.0, 0.0), corner + glm::dvec2(1.0, 1.0), corner + glm::dvec2(0.0, 1.0)
    };
    for (std::size_t side = 0; side < card.size(); ++side) {
        const std::vector<glm::dvec2> shape = std::exchange(kept, {});
        for (std::size_t i = 0; i < shape.size(); ++i) {
            const glm::dvec2 &from = shape[i];
            const glm::dvec2 &to = shape[(i + 1U) % shape.size()];
            const double at_from = inside(side, from);
            const double at_to = inside(side, to);
            if (at_from >= 0.0) { kept.push_back(from); }
            if (at_from * at_to < 0.0) { kept.push_back(from + (to - from) * (at_from / (at_from - at_to))); }
        }
    }
    return 0.5 * std::abs(doubled_area(kept));
}

// The near card's share of every pixel the camera sees, `shift` units further right.
std::vector<double> near_card_shares(EngineHarness &harness, uint32_t width, uint32_t height, float shift = 0.0F)
{
    const glm::dmat4 clip(harness_view_projection(harness, width, height));
    const std::array<glm::vec3, 4> corners = {
        NEAR_CORNER - NEAR_ACROSS - NEAR_UP, NEAR_CORNER - NEAR_UP, NEAR_CORNER, NEAR_CORNER - NEAR_ACROSS
    };
    std::array<glm::dvec2, 4> card{};
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const glm::dvec4 at = clip * glm::dvec4(glm::dvec3(corners[i] + glm::vec3(shift, 0.0F, 0.0F)), 1.0);
        card[i] = (glm::dvec2(at) / at.w * 0.5 + 0.5) * glm::dvec2(width, height);
    }
    std::vector<double> shares(static_cast<std::size_t>(width) * height);
    for (std::size_t pixel = 0; pixel < shares.size(); ++pixel) {
        shares[pixel] = covered_share(glm::dvec2(pixel % width, pixel / width), card);
    }
    return shares;
}

// temporal_shown and temporal_radiance at exposure 1: the space the means are taken in, and back.
glm::dvec3 shown_of(const glm::dvec3 &rgb) { return rgb / (1.0 + glm::dot(rgb, glm::dvec3(0.2126, 0.7152, 0.0722))); }

glm::dvec3 radiance_of(const glm::dvec3 &shown)
{ return shown / (1.0 - glm::dot(shown, glm::dvec3(0.2126, 0.7152, 0.0722))); }

// How far pixels lie from their exact shares of the two cards, as shares: over the edges, and the worst away from them.
struct CoverageError
{
    std::size_t edge = 0;
    double rms = 0.0;
    double worst = 0.0;
    double flat = 0.0;
};

// Whether no edge passes within `reach` pixels of `pixel`.
bool clear_of_edges(const std::vector<double> &shares, uint32_t width, std::size_t pixel, int reach)
{
    const int columns = static_cast<int>(width);
    const int rows = static_cast<int>(shares.size() / width);
    const int column = static_cast<int>(pixel % width);
    const int row = static_cast<int>(pixel / width);
    for (int y = std::max(row - reach, 0); y <= std::min(row + reach, rows - 1); ++y) {
        for (int x = std::max(column - reach, 0); x <= std::min(column + reach, columns - 1); ++x) {
            if (shares[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)] != shares[pixel]) {
                return false;
            }
        }
    }
    return true;
}

CoverageError coverage_error(const std::vector<float> &hdr,
  const std::vector<double> &shares,
  uint32_t width,
  int clear = 0,
  const CardShades &shades = CALM_SHADES)
{
    const glm::dvec3 near_shown = shown_of(shades.near_card);
    const glm::dvec3 far_shown = shown_of(shades.far_card);
    CoverageError error;
    double squares = 0.0;
    for (std::size_t pixel = 0; pixel < std::min(shares.size(), hdr.size() / 4U); ++pixel) {
        const glm::dvec3 found = shown_of(glm::dvec3(hdr[pixel * 4U], hdr[pixel * 4U + 1U], hdr[pixel * 4U + 2U]));
        const double off =
          glm::length(found - glm::mix(far_shown, near_shown, shares[pixel])) / glm::length(near_shown - far_shown);
        if (shares[pixel] > 0.0 && shares[pixel] < 1.0) {
            ++error.edge;
            squares += off * off;
            error.worst = std::max(error.worst, off);
        } else if (off > error.flat && clear_of_edges(shares, width, pixel, clear)) {
            error.flat = off;
        }
    }
    error.rms = std::sqrt(squares / static_cast<double>(std::max<std::size_t>(error.edge, 1U)));
    return error;
}

std::ostream &operator<<(std::ostream &out, const CoverageError &error)
{
    return out << error.rms << " rms, " << error.worst << " at worst over " << error.edge << " edge pixels, "
               << error.flat << " off them";
}

}// namespace

// Seventy frames from one place: every pixel of an edge holds its share of both sides, which one frame misses by far.
TEST(GoldenRender, TemporalAaReachesAnEdgesExactCoverageInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards();
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    face_the_two_cards(harness);
    const ScopedValidationErrorCounter validation_errors;

    for (const ResolvedMode &mode : RESOLVED_MODES) {
        SCOPED_TRACE(mode.name);
        if (!start_a_mean(harness, mode)) { continue; }
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> first = harness.capture_hdr_frame(width, height);
        harness.render_frames(68);
        const std::vector<float> seventieth = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(first.empty());
        ASSERT_EQ(seventieth.size(), first.size());
        EXPECT_EQ(frames_in_mean(first), std::pair(1.0F, 1.0F)) << "the mean did not start over";
        EXPECT_EQ(frames_in_mean(seventieth), std::pair(64.0F, 64.0F)) << "a still picture's mean is not full";

        const std::vector<double> shares = near_card_shares(harness, width, height);
        const CoverageError one = coverage_error(first, shares, width);
        const CoverageError settled = coverage_error(seventieth, shares, width);
        GTEST_LOG_(INFO) << mode.name << ", one frame: " << one;
        GTEST_LOG_(INFO) << mode.name << ", seventy: " << settled;
        ASSERT_GT(one.edge, height) << "the card's edges cross too few pixels";
        EXPECT_GT(one.rms, 0.1) << "one frame is smooth already, so the measure sees no mean";
        EXPECT_LT(settled.rms, 0.02);
        EXPECT_LT(settled.worst, 0.06);
        // The G-buffer keeps 8 bits of a card's colour.
        EXPECT_LT(settled.flat, 0.008);
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the resolve logged a validation error";
}

// A scene of a quarter of the output's pixels fills them all over the frames, better than one frame that draws each.
TEST(GoldenRender, TemporalAaFillsAHalfScaleScenesPictureInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards();
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_two_cards(harness);
    // Both read the picture the mean fills.
    renderer_vars.auto_exposure = true;
    renderer_vars.bloom_strength = 0.6F;
    const ScopedValidationErrorCounter validation_errors;

    for (const ResolvedMode &mode : { RESOLVED_MODES[0], RESOLVED_MODES[1], RESOLVED_MODES[2], MULTISAMPLED_MODE }) {
        SCOPED_TRACE(mode.name);
        renderer_vars.render_scale = 1.0F;
        if (!start_a_mean(harness, mode)) { continue; }
        renderer_vars.temporal_aa = false;
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> single = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(single.empty());
        const std::vector<double> shares = near_card_shares(harness, width, height);
        const CoverageError one = coverage_error(single, shares, width);

        renderer_vars.render_scale = 0.5F;
        uint32_t scene_width = 0;
        uint32_t scene_height = 0;
        ASSERT_FALSE(harness.capture_hdr_frame(scene_width, scene_height).empty());
        EXPECT_EQ(scene_width, (width + 1U) / 2U) << "without a mean post stretches the scene";
        renderer_vars.temporal_aa = true;
        harness.render_frames(250);
        uint32_t mean_width = 0;
        uint32_t mean_height = 0;
        const std::vector<float> filled = harness.capture_hdr_frame(mean_width, mean_height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_EQ(std::pair(mean_width, mean_height), std::pair(width, height)) << "the mean is not the output's size";
        const CoverageError settled = coverage_error(filled, shares, width, 2);
        GTEST_LOG_(INFO) << mode.name << ", one frame at full scale: " << one;
        GTEST_LOG_(INFO) << mode.name << ", 250 at half scale: " << settled;
        // One frame with MSAA is smooth already; its samples averaged over the larger pixels would leave twice this.
        EXPECT_LT(settled.rms, std::max(0.5 * one.rms, 0.09));
        EXPECT_LT(settled.flat, 0.01) << "the picture is wrong away from the edges";
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the upscaled frames logged a validation error";
}

// Stripes too fine for a half-scale frame: its textures are read as finely as the output shows them, so the mean has them.
TEST(GoldenRender, TemporalAaKeepsAHalfScaleScenesTextureDetail)
{
    SKIP_WITHOUT_GPU();

    // 64 columns, black and white in turn.
    constexpr const char *kStripes =
      "data:image/png;base64,"
      "iVBORw0KGgoAAAANSUhEUgAAAEAAAABACAIAAAAlC+aJAAAATUlEQVR42u3PMQ0AMBADseNPOmXweyUv3l217WsFBAQEBAQEBAQEBAQEBAQE"
      "BAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBG4fHzXpWv6d4UkAAAAASUVORK5CYII=";
    constexpr float kWallWidth = 60.0F;
    const float pixel =
      2.0F * NEAR_CARD_DISTANCE * std::tan(glm::radians(45.0F) * 0.5F) / (static_cast<float>(WINDOW_HEIGHT) / 4.0F);
    // Three texels on four of the output's pixels.
    const float repeats = kWallWidth / pixel * 0.75F / 64.0F;
    const auto wall = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_striped_wall.gltf", [&](auto &gltf) {
        nlohmann::json material = unlit_material(glm::dvec4(0.8, 0.8, 0.8, 1.0));
        nlohmann::json &texture = material["pbrMetallicRoughness"]["baseColorTexture"];
        texture["index"] = 0;
        texture["extensions"]["KHR_texture_transform"]["scale"] = { repeats, repeats };
        make_card_scene(gltf,
          { material },
          { { 0U, card_node(glm::vec3(0.0F), glm::vec3(kWallWidth, 0.0F, 0.0F), glm::vec3(0.0F, kWallWidth, 0.0F)) } });
        nlohmann::json image;
        image["uri"] = kStripes;
        gltf["images"] = nlohmann::json::array({ image });
        nlohmann::json source;
        source["source"] = 0;
        gltf["textures"] = nlohmann::json::array({ source });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit", "KHR_texture_transform" });
    });
    ASSERT_TRUE(wall.has_value()) << "could not write the striped wall";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_two_cards(harness);

    for (const ResolvedMode &mode : { RESOLVED_MODES[0], RESOLVED_MODES[1], RESOLVED_MODES[2], MULTISAMPLED_MODE }) {
        SCOPED_TRACE(mode.name);
        const auto contrast_at = [&](float scale) {
            renderer_vars.render_scale = scale;
            if (!start_a_mean(harness, mode)) { return -1.0; }
            harness.render_frames(250);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
            const double pixels = static_cast<double>(std::max<std::size_t>(hdr.size() / 4U, 1U));
            double sum = 0.0;
            double squares = 0.0;
            for (std::size_t i = 1; i < hdr.size(); i += 4U) {
                const double value = static_cast<double>(hdr[i]);
                sum += value;
                squares += value * value;
            }
            return std::sqrt(std::max(squares / pixels - (sum / pixels) * (sum / pixels), 0.0));
        };
        const double full = contrast_at(1.0F);
        if (full < 0.0) { continue; }
        const double half = contrast_at(0.5F);
        GTEST_LOG_(INFO) << mode.name << ": the stripes' contrast " << full << ", from half the scale " << half;
        ASSERT_GT(full, 0.1) << "the wall shows no stripes";
        EXPECT_GT(half, 0.5 * full) << "the mean holds a coarser level than the output shows";
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

// While the camera pans the mean follows each card at its own speed, and the bright one never grows over the dark one.
TEST(GoldenRender, TemporalAaKeepsAMovingCamerasEdgesSmooth)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards(STARK_SHADES);
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_two_cards(harness);
    harness.render_frames(SETTLE_FRAMES);
    const float pixel = 2.0F * NEAR_CARD_DISTANCE * std::tan(glm::radians(45.0F) * 0.5F)
                        / static_cast<float>(harness.renderer->sceneExtent().height);
    const auto pan_to = [&](int step) {
        const float moved = static_cast<float>(step) * pixel;
        harness.camera->set_camera_position(glm::vec3(0.37F * moved, 0.23F * moved, NEAR_CARD_DISTANCE));
    };
    constexpr int kRunUp = 40;
    constexpr int kMeasured = 8;

    for (const ResolvedMode &mode : RESOLVED_MODES) {
        SCOPED_TRACE(mode.name);
        pan_to(0);
        if (!start_a_mean(harness, mode)) { continue; }
        for (int step = 0; step < kRunUp; ++step) {
            pan_to(step);
            harness.render_frame();
        }
        // The same views again without it: one frame's error at each.
        double moving = 0.0;
        double single = 0.0;
        double flat = 0.0;
        for (const bool temporal : { true, false }) {
            renderer_vars.temporal_aa = temporal;
            for (int step = kRunUp; step < kRunUp + kMeasured; ++step) {
                pan_to(step);
                uint32_t width = 0;
                uint32_t height = 0;
                const std::vector<float> frame = harness.capture_hdr_frame(width, height);
                ASSERT_FALSE(frame.empty());
                const CoverageError error =
                  coverage_error(frame, near_card_shares(harness, width, height), width, 2, STARK_SHADES);
                (temporal ? moving : single) += error.rms / kMeasured;
                if (!temporal) { continue; }
                flat = std::max(flat, error.flat);
                EXPECT_LE(frames_in_mean(frame).second, 10.0F) << "a moving picture's mean spans more frames";
            }
        }
        GTEST_LOG_(INFO) << mode.name << ": the mean strays " << moving << ", one frame " << single
                         << "; three pixels off the edges at most " << flat;
        EXPECT_LT(moving, 0.5 * single);
        EXPECT_LT(flat, 0.01) << "the edge smears";
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

// A card that slides a part of a pixel a frame: the motion picture finds its last place, so its edges stay smooth.
TEST(GoldenRender, TemporalAaKeepsASlidingCardsEdgesSmooth)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards(STARK_SHADES);
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_two_cards(harness);
    harness.render_frames(SETTLE_FRAMES);
    const ScopedValidationErrorCounter validation_errors;
    const float pixel = 2.0F * NEAR_CARD_DISTANCE * std::tan(glm::radians(45.0F) * 0.5F)
                        / static_cast<float>(harness.renderer->sceneExtent().height);
    auto &scene_vars = harness.settings.scene;
    const auto slide_to = [&](int step) {
        scene_vars.model_position[0] = 0.37F * static_cast<float>(step) * pixel;
        scene_vars.model_transform_changed = true;
    };
    constexpr int kRunUp = 40;
    constexpr int kMeasured = 8;

    for (const ResolvedMode &mode : RESOLVED_MODES) {
        SCOPED_TRACE(mode.name);
        slide_to(0);
        if (!start_a_mean(harness, mode)) { continue; }
        for (int step = 0; step < kRunUp; ++step) {
            slide_to(step);
            harness.render_frame();
        }
        // The same places again without it: one frame's error at each.
        double sliding = 0.0;
        double single = 0.0;
        double flat = 0.0;
        for (const bool temporal : { true, false }) {
            renderer_vars.temporal_aa = temporal;
            for (int step = kRunUp; step < kRunUp + kMeasured; ++step) {
                slide_to(step);
                uint32_t width = 0;
                uint32_t height = 0;
                const std::vector<float> frame = harness.capture_hdr_frame(width, height);
                ASSERT_FALSE(frame.empty());
                const CoverageError error = coverage_error(frame,
                  near_card_shares(harness, width, height, scene_vars.model_position[0]),
                  width,
                  2,
                  STARK_SHADES);
                (temporal ? sliding : single) += error.rms / kMeasured;
                if (temporal) { flat = std::max(flat, error.flat); }
            }
        }
        GTEST_LOG_(INFO) << mode.name << ": the sliding card's mean strays " << sliding << ", one frame " << single
                         << "; three pixels off the edges at most " << flat;
        EXPECT_LT(sliding, 0.5 * single);
        EXPECT_LT(flat, 0.02) << "the edge smears";
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the motion picture logged a validation error";
}

// A card that jumps aside leaves nothing behind from the first frame on, and the edge it lands on settles again.
TEST(GoldenRender, TemporalAaLeavesNoTrailBehindAMovedCard)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards();
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    face_the_two_cards(harness);
    // The far card fills the picture from either place, so only the near one's edges move.
    constexpr float kAside = 0.8F;
    auto &scene_vars = harness.settings.scene;
    const auto move_the_card_to = [&](float across) {
        scene_vars.model_position[0] = across;
        scene_vars.model_transform_changed = true;
    };

    for (const ResolvedMode &mode : RESOLVED_MODES) {
        SCOPED_TRACE(mode.name);
        move_the_card_to(0.0F);
        const bool drawn = start_a_mean(harness, mode);
        scene_vars.model_transform_changed = false;
        if (!drawn) { continue; }
        harness.render_frames(70);
        move_the_card_to(kAside);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> first = harness.capture_hdr_frame(width, height);
        scene_vars.model_transform_changed = false;
        harness.render_frames(68);
        const std::vector<float> later = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(first.empty());
        const std::vector<double> shares = near_card_shares(harness, width, height, kAside);
        const CoverageError at_once = coverage_error(first, shares, width, 1);
        const CoverageError settled = coverage_error(later, shares, width);
        GTEST_LOG_(INFO) << mode.name << ", at once: " << at_once;
        GTEST_LOG_(INFO) << mode.name << ", settled: " << settled;
        EXPECT_LT(at_once.flat, 0.01) << "the card left a trail";
        // Where an edge has come to lie the history is the other card's, of which one frame's clip lets most through.
        EXPECT_LT(settled.rms, 0.045);
        EXPECT_LT(settled.flat, 0.04);
    }
}

// The mean takes the clouds in, and bloom and post leave them alone then, so the display shows them once.
TEST(GoldenRender, TemporalAaCompositesTheCloudsOnce)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.render_scale = 0.25F;
    auto &scene_vars = harness.settings.scene;
    scene_vars.cloud_shadows = false;
    scene_vars.cloud_coverage_threshold = 0.3F;
    place_cloud_box(scene_vars, glm::vec3(0.0F, 6.0F, 12.0F), glm::vec3(6.0F, 3.0F, 3.0F), 2.0F);

    const auto mean_gap = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
        double sum = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i) { sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])); }
        return sum / static_cast<double>(std::max<std::size_t>(a.size(), 1U));
    };
    for (const float bloom : { 0.0F, 0.6F }) {
        renderer_vars.bloom_strength = bloom;
        const auto capture = [&](bool temporal, bool clouds) {
            renderer_vars.temporal_aa = temporal;
            scene_vars.clouds_enabled = clouds;
            harness.render_frames(8);
            uint32_t width = 0;
            uint32_t height = 0;
            return harness.capture_frame(width, height);
        };
        const std::vector<uint8_t> resolved = capture(true, true);
        const std::vector<uint8_t> single = capture(false, true);
        const std::vector<uint8_t> clear = capture(false, false);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(single.empty());
        ASSERT_EQ(resolved.size(), single.size());
        ASSERT_EQ(clear.size(), single.size());
        const double off = mean_gap(resolved, single);
        const double clouded = mean_gap(single, clear);
        GTEST_LOG_(INFO) << "bloom " << bloom << ": the mean is " << off
                         << " levels off one frame, the clouds move it by " << clouded;
        EXPECT_GT(clouded, 5.0) << "too little cloud in view to tell once from twice";
        EXPECT_LT(off, 0.2 * clouded) << "bloom " << bloom;
    }
}

// Another scene, another size and a mode with a mean of its own each start the mean over; the path tracer's stays its own.
TEST(GoldenRender, TheTemporalMeanStartsOverWithAnotherSceneSizeOrMode)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards();
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const auto next_cards = write_two_cards(CALM_SHADES, true);
    ASSERT_TRUE(next_cards.has_value()) << "could not write the cards that replace them";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = face_the_two_cards(harness);
    const glm::vec3 eye = harness.camera->get_camera_position();
    uint32_t width = 0;
    uint32_t height = 0;
    const auto mean_after = [&](int frames) {
        harness.render_frames(frames - 1);
        return frames_in_mean(harness.capture_hdr_frame(width, height));
    };
    ASSERT_TRUE(start_a_mean(harness, RESOLVED_MODES[0]));
    EXPECT_EQ(mean_after(12), std::pair(12.0F, 12.0F));

    // The frames until it landed drew the old scene; the few since are all the mean may hold.
    harness.scene->beginModelReplaceAsync(next_cards->string());
    harness.wait_for_model();
    EXPECT_LE(mean_after(1).second, 4.0F) << "the last scene's mean outlived it";
    // Else a moved view ended the mean, whatever the load did.
    EXPECT_LT(glm::distance(harness.camera->get_camera_position(), eye), 1e-4F) << "the load moved the view";

    EXPECT_GE(mean_after(12).second, 12.0F) << "the new scene's mean does not grow";
    // The picture's size decides, not the scene's in it.
    renderer_vars.render_scale = 0.5F;
    EXPECT_GT(mean_after(1).second, 4.0F) << "another render scale ended the mean";
    renderer_vars.render_scale = 1.0F;
    harness.render_frame();
    harness.resize_window(WINDOW_WIDTH / 2, WINDOW_HEIGHT / 2);
    EXPECT_LE(mean_after(2).second, 2.0F) << "another size kept the mean";
    EXPECT_GE(mean_after(4).second, 4.0F) << "the resized picture's mean does not grow";

    if (!harness.renderer->tracesRays()) { return; }
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    const auto path_traced = [&](bool temporal) {
        renderer_vars.temporal_aa = temporal;
        renderer_vars.pathTracing = false;
        harness.render_frames(SETTLE_FRAMES);
        renderer_vars.pathTracing = true;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_hdr_frame(width, height);
    };
    const std::vector<float> with = path_traced(true);
    const std::vector<std::string> stages = harness.renderer->renderStageRegistry().lastRecorded();
    EXPECT_EQ(std::ranges::count(stages, "temporal"), 0) << "a path-traced frame was resolved";
    // The next frame's mean must not hold what the last raster frame left before the path tracer took over.
    renderer_vars.pathTracing = false;
    EXPECT_EQ(mean_after(1), std::pair(1.0F, 1.0F)) << "the mean outlived the path-traced frames";
    ASSERT_FALSE(with.empty());
    EXPECT_EQ(path_traced(false), with) << "temporal AA moved a path-traced picture";
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

// F12's shot is a mean of its own, smooth where one frame is jagged; the screen's goes on after it.
TEST(GoldenRender, AScreenshotUnderTemporalAaIsSmoothAndKeepsTheScreensMean)
{
    SKIP_WITHOUT_GPU();

    const auto cards = write_two_cards();
    ASSERT_TRUE(cards.has_value()) << "could not write the two cards";
    const std::string cards_path = cards->string();
    const ScopedModelOverride model_override(cards_path.c_str());
    const Kataglyphis::TestSupport::ScopedTempDir dir("f12-temporal");
    ASSERT_FALSE(dir.path().empty());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.renderer->setScreenshotDirectory(dir.path());
    auto &renderer_vars = face_the_two_cards(harness);
    ASSERT_TRUE(start_a_mean(harness, RESOLVED_MODES[0]));
    const ScopedValidationErrorCounter validation_errors;
    harness.render_frames(20);
    renderer_vars.screenshot_requested = true;
    harness.render_frame();
    harness.renderer->waitForScreenshots();
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<float> after = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(frames_in_mean(after), std::pair(22.0F, 22.0F)) << "the shot changed the screen's mean";
    EXPECT_LT(coverage_error(after, near_card_shares(harness, width, height), width).rms, 0.05)
      << "the screen's mean lost what it held";
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the shot logged a validation error";

    const SavedPicture shot = read_png(dir.path() / "screenshot-000.png");
    ASSERT_FALSE(shot.rgba.empty()) << "the shot saved no PNG";
    const std::vector<double> shares = near_card_shares(harness, shot.width, shot.height);
    // In display levels, against the same pixels drawn from one sample each.
    double shot_squares = 0.0;
    double single_squares = 0.0;
    std::size_t edge = 0;
    const auto levels_at = [](double share) {
        const glm::dvec3 rgb =
          radiance_of(glm::mix(shown_of(CALM_SHADES.far_card), shown_of(CALM_SHADES.near_card), share));
        return glm::dvec3(post_display_level(rgb.r), post_display_level(rgb.g), post_display_level(rgb.b));
    };
    for (std::size_t pixel = 0; pixel < shares.size(); ++pixel) {
        if (shares[pixel] <= 0.0 || shares[pixel] >= 1.0) { continue; }
        ++edge;
        const glm::dvec3 exact = levels_at(shares[pixel]);
        const glm::dvec3 found(shot.rgba[pixel * 4U], shot.rgba[pixel * 4U + 1U], shot.rgba[pixel * 4U + 2U]);
        const glm::dvec3 single = levels_at(shares[pixel] < 0.5 ? 0.0 : 1.0);
        shot_squares += glm::dot(found - exact, found - exact);
        single_squares += glm::dot(single - exact, single - exact);
    }
    const double count = static_cast<double>(std::max<std::size_t>(edge, 1U));
    GTEST_LOG_(INFO) << "the shot's " << edge << " edge pixels stray " << std::sqrt(shot_squares / count)
                     << " levels, one frame's " << std::sqrt(single_squares / count);
    ASSERT_GT(edge, 1000U) << "the card's edges cross too few pixels";
    EXPECT_LT(shot_squares, 0.05 * single_squares) << "the shot is jagged";
}

namespace {

constexpr int kBallColumns = 8;
constexpr int kBallRows = 6;
constexpr float kBallRadius = 0.05F;
// In radii of a five pixel ball, no whole number of pixels: every ball lies elsewhere between them.
constexpr float kBallPitch = 27.37F / 5.0F * kBallRadius;

glm::vec2 ball_centre(int column, int row)
{
    return kBallPitch
           * glm::vec2(static_cast<float>(column) - 0.5F * static_cast<float>(kBallColumns - 1),
             static_cast<float>(row) - 0.5F * static_cast<float>(kBallRows - 1));
}

// Polished metal balls side by side at z = 0; false when the files could not be written.
bool write_balls(const std::filesystem::path &obj)
{
    std::filesystem::path material = obj;
    material.replace_extension(".mtl");
    std::ofstream(material) << "newmtl metal\nKd 1 1 1\nPm 1\nPr 0.1\n";

    constexpr int kColumns = 48;
    constexpr int kRows = 24;
    std::ofstream out(obj);
    out << "mtllib " << material.filename().string() << "\nusemtl metal\n";
    int first = 1;
    for (int ball = 0; ball < kBallColumns * kBallRows; ++ball) {
        const glm::vec3 centre(ball_centre(ball % kBallColumns, ball / kBallColumns), 0.0F);
        for (int row = 0; row <= kRows; ++row) {
            const float theta = std::numbers::pi_v<float> * static_cast<float>(row) / static_cast<float>(kRows);
            for (int column = 0; column < kColumns; ++column) {
                const float phi =
                  2.0F * std::numbers::pi_v<float> * static_cast<float>(column) / static_cast<float>(kColumns);
                const glm::vec3 n(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi));
                const glm::vec3 p = centre + n * kBallRadius;
                out << "v " << p.x << ' ' << p.y << ' ' << p.z << "\nvn " << n.x << ' ' << n.y << ' ' << n.z << '\n';
            }
        }
        const auto corner = [&](int row, int column) {
            const std::string index = std::to_string(first + row * kColumns + column % kColumns);
            return ' ' + index + "//" + index;
        };
        for (int row = 0; row < kRows; ++row) {
            for (int column = 0; column < kColumns; ++column) {
                out << 'f' << corner(row, column) << corner(row, column + 1) << corner(row + 1, column) << "\nf"
                    << corner(row, column + 1) << corner(row + 1, column + 1) << corner(row + 1, column) << '\n';
            }
        }
        first += (kRows + 1) * kColumns;
    }
    return out.good();
}

}// namespace

// Specular anti-aliasing: a highlight smaller than a pixel gives off the same light wherever it falls between the pixels.
TEST(GoldenRender, AHighlightSmallerThanAPixelShinesTheSameBetweenThePixels)
{
    SKIP_WITHOUT_GPU();

    const Kataglyphis::TestSupport::ScopedTempDir folder("kataglyphis_balls");
    const std::string balls_path = (folder.path() / "balls.obj").string();
    ASSERT_TRUE(write_balls(balls_path)) << "could not write " << balls_path;
    const ScopedModelOverride model_override(balls_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    scene_vars.skybox_enabled = false;
    scene_vars.directional_light_ambient = 0.0F;
    scene_vars.directional_light_radiance = 5.0F;
    // The Sun high behind the camera: its highlight lies well inside each ball.
    scene_vars.directional_light_direction[0] = 0.3F;
    scene_vars.directional_light_direction[1] = 0.4F;
    scene_vars.directional_light_direction[2] = 1.0F;
    scene_vars.camera_fov = 20.0F;
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    // As far away as makes a ball's radius five pixels.
    uint32_t width = 0;
    uint32_t height = 0;
    ASSERT_FALSE(harness.capture_hdr_frame(width, height).empty());
    const float pixel = kBallRadius / 5.0F;
    harness.camera->set_camera_position(
      glm::vec3(0.0F, 0.0F, pixel * static_cast<float>(height) / (2.0F * std::tan(glm::radians(10.0F)))));

    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const char *name = path == RasterizationMode::Forward ? "forward" : "deferred";
        renderer_vars.rasterizationMode = path;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
        ASSERT_EQ(hdr.size(), static_cast<std::size_t>(width) * height * 4U) << name;

        std::vector<double> light;
        for (int ball = 0; ball < kBallColumns * kBallRows; ++ball) {
            const glm::vec2 centre = ball_centre(ball % kBallColumns, ball / kBallColumns) / pixel;
            const glm::vec2 middle(
              0.5F * static_cast<float>(width) + centre.x, 0.5F * static_cast<float>(height) - centre.y);
            constexpr float kReach = 7.0F;
            double sum = 0.0;
            for (auto y = static_cast<uint32_t>(middle.y - kReach); y <= static_cast<uint32_t>(middle.y + kReach);
              ++y) {
                for (auto x = static_cast<uint32_t>(middle.x - kReach); x <= static_cast<uint32_t>(middle.x + kReach);
                  ++x) {
                    // Green: the switched-off sky is a navy that has none.
                    sum += static_cast<double>(hdr[(static_cast<std::size_t>(y) * width + x) * 4U + 1U]);
                }
            }
            light.push_back(sum);
        }
        const auto count = static_cast<double>(light.size());
        const double mean = std::accumulate(light.begin(), light.end(), 0.0) / count;
        const double variance = std::accumulate(light.begin(), light.end(), 0.0, [mean](double sum, double each) {
            return sum + (each - mean) * (each - mean);
        }) / count;
        const double spread = std::sqrt(variance) / mean;
        GTEST_LOG_(INFO) << name << ": a ball gives off " << mean << ", spread " << spread;
        EXPECT_GT(mean, 0.1) << name << ": the balls are dark";
        EXPECT_LT(spread, 0.2) << name << ": the highlights sparkle";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}
