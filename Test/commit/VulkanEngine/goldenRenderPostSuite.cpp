// Goldens: the post chain's exposure, auto exposure, bloom and SSAO, each graded against the frame's own radiance.

#include <map>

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
    if (harness.renderer->supportsHardwareRaytracing()) {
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
        const float towards = glm::dot(direction, normal());
        if (std::abs(towards) < 1e-6F) { return std::nullopt; }
        const float distance = glm::dot(centre - origin, normal()) / towards;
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

// The cosine-weighted light rays find left at `point`; an occluder fades over the radius's last part as in gtao.slang.
float light_left(const glm::vec3 &point, const glm::vec3 &normal, float radius)
{
    constexpr int kSide = 24;
    constexpr float kFalloff = 0.615F;
    const glm::vec3 across = glm::normalize(glm::cross(normal, glm::vec3(1.0F, 0.0F, 0.0F)));
    const glm::vec3 along = glm::cross(normal, across);
    float hidden = 0.0F;
    for (int ray = 0; ray < kSide * kSide; ++ray) {
        const float share = (static_cast<float>(ray % kSide) + 0.5F) / static_cast<float>(kSide);
        const float turn = (static_cast<float>(ray / kSide) + 0.5F) / static_cast<float>(kSide);
        const float angle = turn * 2.0F * std::numbers::pi_v<float>;
        const glm::vec3 flat = across * std::cos(angle) + along * std::sin(angle);
        const std::optional<QuadHit> hit =
          nearest_quad(point, flat * std::sqrt(share) + normal * std::sqrt(1.0F - share));
        if (hit) { hidden += std::clamp((radius - hit->distance) / (radius * kFalloff), 0.0F, 1.0F); }
    }
    return 1.0F - hidden / static_cast<float>(kSide * kSide);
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
OcclusionAgreement compare_with_rays(EngineHarness &harness,
  const std::vector<float> &with,
  const std::vector<float> &without,
  uint32_t width,
  uint32_t height,
  float radius)
{
    const glm::mat4 to_world = harness_inverse_view_projection(harness, width, height);
    const glm::vec3 eye = harness.camera->get_camera_position();
    OcclusionAgreement result;
    double squares = 0.0;
    double sum = 0.0;
    const auto direction_at = [&](std::size_t pixel, float across, float down) {
        const glm::vec2 at((static_cast<float>(pixel % width) + across) / static_cast<float>(width),
          (static_cast<float>(pixel / width) + down) / static_cast<float>(height));
        const glm::vec4 far_point = to_world * glm::vec4(at * 2.0F - 1.0F, FAR_DEPTH, 1.0F);
        return glm::normalize(glm::vec3(far_point) / far_point.w - eye);
    };
    // The rasteriser may give a pixel whose centre lies on an edge to either side.
    const auto on_an_edge = [&](std::size_t pixel, std::size_t quad) {
        constexpr std::array<glm::vec2, 4> kAbout = {
            glm::vec2(0.49F, 0.49F), glm::vec2(0.51F, 0.49F), glm::vec2(0.49F, 0.51F), glm::vec2(0.51F, 0.51F)
        };
        return std::ranges::any_of(kAbout, [&](const glm::vec2 &at) {
            const std::optional<QuadHit> hit = nearest_quad(eye, direction_at(pixel, at.x, at.y));
            return !hit || hit->quad != quad;
        });
    };
    const std::size_t pixels = std::min(with.size(), without.size()) / 4U;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        const glm::vec3 direction = direction_at(pixel, 0.5F, 0.5F);
        const std::optional<QuadHit> hit = nearest_quad(eye, direction);
        if (!hit || without[pixel * 4U + 1U] <= 0.0F || on_an_edge(pixel, hit->quad)) { continue; }
        const float light = with[pixel * 4U + 1U] / without[pixel * 4U + 1U];
        const glm::vec3 point = eye + direction * hit->distance;
        // How far the other of the two surfaces is.
        const float apart = std::max(point.y, point.z + 1.0F);
        if (hit->quad >= kFirstCard) {
            ++result.cards;
            result.cards_darkest = std::min(result.cards_darkest, light);
        } else if (apart > 1.25F * radius) {
            // The blur carries the corner's darkness a few pixels past the radius.
            ++result.open;
            result.open_darkest = std::min(result.open_darkest, light);
        } else if (apart < 0.9F * radius && pixel % 41U == 0U) {
            const double off = static_cast<double>(light)
                               - static_cast<double>(light_left(point, CORNER_SCENE[hit->quad].normal(), radius));
            ++result.corner;
            squares += off * off;
            sum += off;
        }
    }
    const double count = static_cast<double>(std::max<std::size_t>(result.corner, 1U));
    result.rms = std::sqrt(squares / count);
    result.mean = sum / count;
    return result;
}

}// namespace

// At either radius a corner keeps the light rays find there; open ground and the cards' last pixels keep all of theirs.
TEST(GoldenRender, SsaoLeavesACornerTheLightThatRaysFind)
{
    SKIP_WITHOUT_GPU();

    const auto corner = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_corner.gltf", [](auto &gltf) {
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
    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        renderer_vars.rasterizationMode = path;
        for (const View &view : views) {
            harness.gui->setOverlayVisible(view.docked);
            harness.camera->set_camera_position(view.eye);
            harness.camera->set_orientation(-90.0F, view.pitch);
            uint32_t width = 0;
            uint32_t height = 0;
            const auto capture = [&](float strength, float radius) {
                renderer_vars.ssao_strength = strength;
                renderer_vars.ssao_radius = radius;
                harness.render_frames(SETTLE_FRAMES);
                return harness.capture_hdr_frame(width, height);
            };
            const std::vector<float> without = capture(0.0F, 0.6F);
            for (const float radius : { 0.6F, 0.3F }) {
                const std::vector<float> with = capture(1.0F, radius);
                ASSERT_FALSE(harness.renderer->hasDeviceLost());
                ASSERT_EQ(with.size(), without.size());
                const OcclusionAgreement found = compare_with_rays(harness, with, without, width, height, radius);
                const std::string name = std::string(path == RasterizationMode::Forward ? "forward, " : "deferred, ")
                                         + view.name + ", radius " + std::to_string(radius);
                GTEST_LOG_(INFO) << name << ": " << found.corner << " corner points stray " << found.rms << " (rms), "
                                 << found.mean << " (mean); darkest of " << found.open << " open pixels "
                                 << found.open_darkest << ", of the cards' " << found.cards << " "
                                 << found.cards_darkest;
                ASSERT_GT(found.corner, 200U) << name << ": the corner fills too little of the view";
                ASSERT_GT(std::min(found.open, found.cards), 1000U) << name << ": nothing open is in view";
                EXPECT_LT(found.rms, 0.08) << name;
                EXPECT_LT(std::abs(found.mean), 0.03) << name;
                EXPECT_GT(found.open_darkest, 0.95F) << name << ": open ground hides its own sky";
                EXPECT_GT(found.cards_darkest, 0.95F) << name << ": the corner's occlusion reaches over a card's edge";
            }
        }
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the occlusion logged a validation error";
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
    if (harness.renderer->supportsHardwareRaytracing()) {
        modes.push_back({ "ray traced", RasterizationMode::Forward, true });
    }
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
