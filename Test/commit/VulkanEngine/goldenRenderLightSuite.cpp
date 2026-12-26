// Goldens: cascaded and punctual shadows, punctual and directional lights, and the deferred path matching forward.

// Before the harness, whose imports a later #include must not follow.
#include "ScopedTempDir.hpp"
#include "common/Globals.hpp"
#include "common/host_device_shared_vars.hpp"
#include "scene/light/punctual_light/TileLightGrid.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.gui_scene_shared_vars;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

using Kataglyphis::Test::GoldenMetrics::compare_shadow_masks;
using Kataglyphis::Test::GoldenMetrics::ShadowAgreement;

using Kataglyphis::TestSupport::frameCaptureAvailable;

// A grey plane under a red point light (x -1.2) and a green spot light (x 1.5) pointing down; OxidANT's fixture.
std::string punctual_lights_model() { return Kataglyphis::TestSupport::oxidantGltfFixture("point_light.gltf"); }
// That plane under a 4098 lx directional light, the Colosseum's sun, on a turned and scaled node, and the red light.
constexpr const char *DIRECTIONAL_LIGHT_MODEL = "Models/GltfTest/directional_light.gltf";

}// namespace

// Disabled: measures what each PCF radius changes on the rig (MAX_PCF_RADIUS, docs/source/gpu-golden-testing.md).
TEST(GoldenRender, DISABLED_PcfRadiusSweepMeasuresTheShadowRig)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    const auto &timings = harness.feedback.gpuTimings;
    harness.useForwardRaster();
    scene_vars.shadows_enabled = true;
    harness.render_frames(WARMUP_FRAMES);

    // Past GpuPassAverage's window, so each radius's pass times are its own.
    constexpr int TIMED_FRAMES = static_cast<int>(Kataglyphis::GpuTimingSubsystem::GpuPassAverage::WINDOW) + 3;
    using Frame = std::vector<uint8_t>;
    struct Sample
    {
        int radius;
        Frame on;
        Frame off;
        double main_ms;
        double shadow_ms;
        double wall_ms;
    };
    std::vector<Sample> samples;
    uint32_t width = 0;
    uint32_t height = 0;
    for (int radius = 0; radius <= MAX_PCF_RADIUS; ++radius) {
        scene_vars.pcf_radius = radius;
        scene_vars.cascaded_shadow_intensity = 1.0F;
        const auto start = std::chrono::steady_clock::now();
        harness.render_frames(TIMED_FRAMES);
        const double wall_ms =
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / TIMED_FRAMES;
        const double main_ms = static_cast<double>(timings.pass_ms[static_cast<size_t>(GpuTimedPass::Main)]);
        const double shadow_ms =
          static_cast<double>(timings.pass_ms[static_cast<size_t>(GpuTimedPass::ShadowCascades)]);
        std::vector<uint8_t> on = harness.capture_frame(width, height);
        // The off frame holds this radius's GUI text, so overlay pixels that move with the slider can be masked.
        scene_vars.cascaded_shadow_intensity = 0.0F;
        harness.render_frames(SETTLE_FRAMES);
        std::vector<uint8_t> off = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost at radius " << radius;
        samples.push_back({ radius, std::move(on), std::move(off), main_ms, shadow_ms, wall_ms });
    }
    ASSERT_GE(samples.size(), 2U);

    // A kernel without a receiver-plane bias darkens lit receivers too, so penumbra and lit area are measured apart.
    const size_t pixel_count = static_cast<size_t>(width) * height;
    const std::vector<uint8_t> &unshadowed = samples.front().off;
    const std::vector<uint8_t> &hard = samples.front().on;
    std::vector<int> shadowed_prefix((static_cast<size_t>(width) + 1U) * (height + 1U), 0);
    std::vector<bool> noisy(pixel_count, false);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * width + x;
            for (const Sample &sample : samples) {
                noisy[pixel] =
                  noisy[pixel] || std::abs(luminance_of(sample.off, pixel) - luminance_of(unshadowed, pixel)) >= 1.0;
            }
            const int shadowed = luminance_of(unshadowed, pixel) - luminance_of(hard, pixel) >= 2.0 ? 1 : 0;
            const size_t at = (static_cast<size_t>(y) + 1U) * (width + 1U) + x + 1U;
            shadowed_prefix[at] = shadowed + shadowed_prefix[at - 1U] + shadowed_prefix[at - (width + 1U)]
                                  - shadowed_prefix[at - (width + 1U) - 1U];
        }
    }
    // Near: within PENUMBRA_PX of the smallest radius's shadow, where softening shows; far: lit pixels beyond it.
    constexpr uint32_t PENUMBRA_PX = 16U;
    const auto shadow_within = [&](uint32_t x, uint32_t y) {
        const size_t x0 = x > PENUMBRA_PX ? x - PENUMBRA_PX : 0U;
        const size_t y0 = y > PENUMBRA_PX ? y - PENUMBRA_PX : 0U;
        const size_t x1 = std::min<size_t>(width, x + PENUMBRA_PX + 1U);
        const size_t y1 = std::min<size_t>(height, y + PENUMBRA_PX + 1U);
        const auto row = [&](size_t yy) { return yy * (width + 1U); };
        return shadowed_prefix[row(y1) + x1] - shadowed_prefix[row(y0) + x1] - shadowed_prefix[row(y1) + x0]
                 + shadowed_prefix[row(y0) + x0]
               > 0;
    };
    std::vector<int> region(pixel_count, 0);
    size_t near_pixels = 0;
    size_t far_pixels = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * width + x;
            if (noisy[pixel]) { continue; }
            region[pixel] = shadow_within(x, y) ? 1 : 2;
            ++(region[pixel] == 1 ? near_pixels : far_pixels);
        }
    }
    ASSERT_GT(near_pixels, 0U) << "No shadow at the smallest radius; the sweep measured nothing.";
    ASSERT_GT(far_pixels, 0U);

    // Mean change and share moving >= 3 levels (0..255 luma); signed_delta: how much darker a is than b.
    const auto compare = [&](const Frame &a, const Frame &b, int which, bool signed_delta) {
        double sum = 0.0;
        size_t moved = 0;
        size_t count = 0;
        for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
            if (region[pixel] != which) { continue; }
            const double raw = luminance_of(b, pixel) - luminance_of(a, pixel);
            const double delta = signed_delta ? raw : std::abs(raw);
            sum += delta;
            if (delta >= 3.0) { ++moved; }
            ++count;
        }
        return std::pair{ sum / static_cast<double>(count), static_cast<double>(moved) / static_cast<double>(count) };
    };

    std::cout << "[  INFO ] PCF sweep on " << SHADOW_RIG_MODEL << ", " << width << "x" << height << "; near "
              << near_pixels << " px, far-lit " << far_pixels << " px\n"
              << "[  INFO ] radius taps | near vs prev: MAD >=3lvl | far-lit darkening: mean >=3lvl | main_ms "
                 "shadow_ms wall_ms\n";
    for (size_t i = 0; i < samples.size(); ++i) {
        const Sample &sample = samples[i];
        const auto [near_mad, near_moved] =
          i == 0 ? std::pair{ 0.0, 0.0 } : compare(sample.on, samples[i - 1].on, 1, false);
        const auto [far_dark, far_moved] = compare(sample.on, unshadowed, 2, true);
        const int taps = (2 * sample.radius + 1) * (2 * sample.radius + 1);
        std::cout << "[  INFO ] " << sample.radius << " " << taps << " | " << near_mad << " " << near_moved << " | "
                  << far_dark << " " << far_moved << " | " << sample.main_ms << " " << sample.shadow_ms << " "
                  << sample.wall_ms << "\n";
    }

    if (const auto out_path = antfrastructure::environment::variable("KATAGLYPHIS_FRAME_DUMP")) {
        for (const Sample &sample : samples) {
            const std::string path = *out_path + "-pcf" + std::to_string(sample.radius) + ".png";
            EXPECT_NE(stbi_write_png(path.c_str(),
                        static_cast<int>(width),
                        static_cast<int>(height),
                        4,
                        sample.on.data(),
                        static_cast<int>(width) * 4),
              0)
              << "Failed to write " << path;
        }
    }
}

// Guards against a shadow map nothing samples; the rig, not the debug scene, is what makes it assertable.
TEST(GoldenRender, ShadowsDarkenSomePixels)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();

    // Only intensity varies, isolating "the shadow map is sampled" from "the shadow pass runs".
    scene_vars.shadows_enabled = true;

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    uint32_t width = 0;
    uint32_t height = 0;

    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> without_shadows = harness.capture_frame(width, height);

    // The overlay's FPS readout flips hundreds of pixels, so mask out whatever moves between identical states.
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> noise_reference = harness.capture_frame(width, height);
    ASSERT_FALSE(without_shadows.empty()) << "Capture without shadows returned no pixels.";

    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> with_shadows = harness.capture_frame(width, height);
    ASSERT_FALSE(with_shadows.empty()) << "Capture with shadows returned no pixels.";

    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_EQ(without_shadows.size(), with_shadows.size());

    // Skybox and overlay swamp a whole-frame mean; per pixel, shadowing can only darken.
    constexpr double CHANGE_THRESHOLD = 4.0;

    const size_t pixel_count = with_shadows.size() / 4U;
    size_t darkened = 0;
    size_t brightened = 0;
    size_t unstable = 0;
    double shadowed_region_sum_with = 0.0;
    double shadowed_region_sum_without = 0.0;

    for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
        // Moved between identical captures: overlay or dither, not shadow.
        if (std::abs(luminance_of(without_shadows, pixel) - luminance_of(noise_reference, pixel)) > CHANGE_THRESHOLD) {
            ++unstable;
            continue;
        }

        const double lum_without = luminance_of(without_shadows, pixel);
        const double lum_with = luminance_of(with_shadows, pixel);
        const double delta = lum_without - lum_with;

        if (delta > CHANGE_THRESHOLD) {
            ++darkened;
            shadowed_region_sum_with += lum_with;
            shadowed_region_sum_without += lum_without;
        } else if (delta < -CHANGE_THRESHOLD) {
            ++brightened;
        }
    }

    const double darkened_fraction =
      pixel_count == 0U ? 0.0 : static_cast<double>(darkened) / static_cast<double>(pixel_count);

    GTEST_LOG_(INFO) << "whole-frame mean luminance: intensity 0.0 = " << mean_luminance(without_shadows)
                     << ", intensity 1.0 = " << mean_luminance(with_shadows) << "; pixels darkened = " << darkened
                     << " (" << (darkened_fraction * 100.0) << "%), brightened = " << brightened
                     << ", unstable/overlay skipped = " << unstable << " of " << pixel_count;

    // 1. A shadowed region must exist at all.
    ASSERT_GT(darkened, 0U) << "Not a single pixel changed when the shadow intensity went from 0.0 to 1.0. "
                               "The cascaded shadow map is rendered but its result never reaches the lighting "
                               "shaders.";
    // Measured, not tuned: shadow-pass culling only halves the signal, so never lower this to pass.
    EXPECT_GT(darkened_fraction, 0.04)
      << "Only " << (darkened_fraction * 100.0)
      << "% of pixels were meaningfully darkened by shadows; expected a visible shadowed region.";

    // 2. Over that region the mean luminance with shadows must be lower.
    const double mean_shadowed = shadowed_region_sum_with / static_cast<double>(darkened);
    const double mean_unshadowed = shadowed_region_sum_without / static_cast<double>(darkened);
    EXPECT_LT(mean_shadowed, mean_unshadowed)
      << "Shadows did not darken the shadowed region: mean luminance " << mean_shadowed
      << " at shadow intensity 1.0 vs " << mean_unshadowed << " at intensity 0.0.";

    // 3. Shadowing only attenuates, so brightened pixels are overlay noise and must stay a minority.
    EXPECT_GT(darkened, brightened * 5U) << darkened << " pixels darkened but " << brightened
                                         << " brightened - raising the shadow intensity must not brighten the image.";
}

// A counter assertion, not a pixel oracle, so no classifier or tonemap hazard.
TEST(GoldenRender, ShadowCasterStatsAreReportedAndZeroWhenShadowsAreOff)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();

    scene_vars.shadows_enabled = true;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    ASSERT_GT(harness.feedback.visibility.shadow_casters_total, 0U)
      << "the renderer reported considering no shadow casters at all; "
         "the shadow visibility counters are not being written";
    EXPECT_LE(harness.feedback.visibility.shadow_casters_drawn, harness.feedback.visibility.shadow_casters_total);

    scene_vars.shadows_enabled = false;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_EQ(harness.feedback.visibility.shadow_casters_total, 0U)
      << "shadow caster counters must be zeroed when the shadow pass does not run";
    EXPECT_EQ(harness.feedback.visibility.shadow_casters_drawn, 0U)
      << "shadow caster counters must be zeroed when the shadow pass does not run";
}

// The raster pass samples the cascade array with shadows off too; a pass that never ran left it UNDEFINED.
TEST(GoldenRender, ShadowsOffFromTheFirstFrameLeaveTheCascadeArraySampleable)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    harness.useForwardRaster();
    harness.settings.scene.shadows_enabled = false;
    // After the harness: the arm64 runner's PowerVR ICD logs loader errors while devices are enumerated.
    ScopedValidationErrorCounter validation_errors;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost with shadows off.";

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "a frame with the shadow pass skipped logged a validation error - VUID-vkCmdDraw-None-09600 "
         "if the cascade depth array was sampled before anything moved it out of UNDEFINED";
}

// The default scene's casters all sit inside every cascade, so only a far-off caster makes the flag observable.
TEST(GoldenRender, DisablingFrustumCullingAlsoDisablesShadowCasterCulling)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    auto &scene_vars = harness.settings.scene;
    auto &renderer_vars = harness.useForwardRaster();

    scene_vars.shadows_enabled = true;

    const glm::mat4 far_placement = glm::translate(glm::mat4(1.0F), glm::vec3(5000.0F, 0.0F, 0.0F));
    const std::optional<uint32_t> far_model = harness.renderer->addModel(SHADOW_RIG_MODEL, far_placement);
    ASSERT_TRUE(far_model.has_value()) << "the far-away caster model failed to load";

    renderer_vars.frustum_culling_enabled = false;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    ASSERT_GT(harness.feedback.visibility.shadow_casters_total, 0U)
      << "the renderer reported considering no shadow casters at all; "
         "the shadow visibility counters are not being written";
    EXPECT_EQ(harness.feedback.visibility.shadow_casters_drawn, harness.feedback.visibility.shadow_casters_total)
      << "with frustum culling disabled, every shadow caster must be drawn regardless of the cascade frusta";

    renderer_vars.frustum_culling_enabled = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_LE(harness.feedback.visibility.shadow_casters_drawn, harness.feedback.visibility.shadow_casters_total);
}

// A shadow that darkens but never moves passes ShadowsDarkenSomePixels and fails here.
TEST(GoldenRender, ShadowsMoveWhenTheLightRotates)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();
    scene_vars.shadows_enabled = true;

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // -51 degrees about Y keeps both shadows on the ground; the band mostly slides in depth, so the masks overlap.
    const glm::vec3 direction_a(scene_vars.directional_light_direction[0],
      scene_vars.directional_light_direction[1],
      scene_vars.directional_light_direction[2]);
    const float rotation_radians = glm::radians(-51.0F);
    const glm::vec3 direction_b(
      glm::rotate(glm::mat4(1.0F), rotation_radians, glm::vec3(0.0F, 1.0F, 0.0F)) * glm::vec4(direction_a, 0.0F));

    const auto set_direction = [&scene_vars](const glm::vec3 &direction) {
        scene_vars.directional_light_direction[0] = direction.x;
        scene_vars.directional_light_direction[1] = direction.y;
        scene_vars.directional_light_direction[2] = direction.z;
    };

    uint32_t width = 0;
    uint32_t height = 0;

    // Direction A: unshadowed, a same-state noise reference, then shadowed.
    set_direction(direction_a);
    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> a_unshadowed = harness.capture_frame(width, height);
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> a_noise_reference = harness.capture_frame(width, height);
    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> a_shadowed = harness.capture_frame(width, height);

    // Direction B: same three-capture pattern.
    set_direction(direction_b);
    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> b_unshadowed = harness.capture_frame(width, height);
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> b_noise_reference = harness.capture_frame(width, height);
    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> b_shadowed = harness.capture_frame(width, height);

    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_FALSE(a_unshadowed.empty()) << "Capture under direction A returned no pixels.";
    ASSERT_EQ(a_unshadowed.size(), a_shadowed.size());
    ASSERT_EQ(a_unshadowed.size(), b_unshadowed.size());
    ASSERT_EQ(a_unshadowed.size(), b_shadowed.size());

    constexpr double CHANGE_THRESHOLD = 4.0;
    const size_t pixel_count = a_unshadowed.size() / 4U;

    // ShadowsDarkenSomePixels' mask, for one light direction.
    const auto build_mask = [pixel_count](const std::vector<uint8_t> &unshadowed,
                              const std::vector<uint8_t> &noise_reference,
                              const std::vector<uint8_t> &shadowed) {
        std::vector<bool> mask(pixel_count, false);
        size_t darkened = 0;
        for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
            if (std::abs(luminance_of(unshadowed, pixel) - luminance_of(noise_reference, pixel)) > CHANGE_THRESHOLD) {
                continue;
            }
            if (luminance_of(unshadowed, pixel) - luminance_of(shadowed, pixel) > CHANGE_THRESHOLD) {
                mask[pixel] = true;
                ++darkened;
            }
        }
        return std::make_pair(mask, darkened);
    };

    const auto [mask_a, darkened_a] = build_mask(a_unshadowed, a_noise_reference, a_shadowed);
    const auto [mask_b, darkened_b] = build_mask(b_unshadowed, b_noise_reference, b_shadowed);

    const double area_a = static_cast<double>(darkened_a) / static_cast<double>(pixel_count);
    const double area_b = static_cast<double>(darkened_b) / static_cast<double>(pixel_count);

    // Two empty masks would otherwise pass by trivially agreeing.
    constexpr double AREA_FLOOR = 0.04;
    EXPECT_GT(area_a, AREA_FLOOR) << "Direction A cast a shadow over only " << (area_a * 100.0)
                                  << "% of pixels; expected a visible shadowed region.";
    EXPECT_GT(area_b, AREA_FLOOR) << "Direction B cast a shadow over only " << (area_b * 100.0)
                                  << "% of pixels; expected a visible shadowed region.";

    size_t intersection = 0;
    size_t mask_union = 0;
    for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
        if (mask_a[pixel] || mask_b[pixel]) {
            ++mask_union;
            if (mask_a[pixel] && mask_b[pixel]) { ++intersection; }
        }
    }
    const size_t symmetric_difference = mask_union - intersection;
    const double moved_fraction =
      mask_union == 0U ? 0.0 : static_cast<double>(symmetric_difference) / static_cast<double>(mask_union);

    GTEST_LOG_(INFO) << "direction A shadowed " << darkened_a << " px (" << (area_a * 100.0)
                     << "%), direction B shadowed " << darkened_b << " px (" << (area_b * 100.0) << "%); mask union "
                     << mask_union << ", symmetric difference " << symmetric_difference << " ("
                     << (moved_fraction * 100.0) << "% of union)";

    // 2026-10-01: RTX 2080 0.370, llvmpipe 0.339; 0.011 with the shadow pass pinned to direction A.
    constexpr double MOVED_FRACTION_THRESHOLD = 0.15;
    EXPECT_GT(moved_fraction, MOVED_FRACTION_THRESHOLD)
      << "Only " << (moved_fraction * 100.0)
      << "% of the shadowed-pixel union differs between the two light directions; the shadow does not appear to "
         "move.";
}

// What one shadow-rig placement is expected to show; the cascade is the one its shadow sits in, -1 for any.
struct ShadowRigCase
{
    const char *name;
    glm::vec3 camera_position;
    glm::vec3 light_travel;
    glm::vec3 model_position;
    float model_yaw_degrees;
    int expected_cascade;
};

// Bounds of the box's corners under `transform`, exact for the quarter-turn yaws the cases use.
WorldBox transformed_box(const WorldBox &box, const glm::mat4 &transform)
{
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 local((corner & 1) != 0 ? box.hi.x : box.lo.x,
          (corner & 2) != 0 ? box.hi.y : box.lo.y,
          (corner & 4) != 0 ? box.hi.z : box.lo.z);
        const glm::vec3 world(transform * glm::vec4(local, 1.0F));
        lo = glm::min(lo, world);
        hi = glm::max(hi, world);
    }
    return WorldBox{ lo, hi };
}

// Pixels the shadow darkens by more than 4 levels, minus any that move between two identical unshadowed frames.
std::vector<bool> measured_shadow_mask(EngineHarness &harness, uint32_t &width, uint32_t &height)
{
    auto &scene_vars = harness.settings.scene;
    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> unshadowed = harness.capture_frame(width, height);
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> noise_reference = harness.capture_frame(width, height);
    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> shadowed = harness.capture_frame(width, height);
    const size_t pixel_count = static_cast<size_t>(width) * height;
    std::vector<bool> mask(pixel_count, false);
    if (unshadowed.size() != pixel_count * 4U || shadowed.size() != unshadowed.size()
        || noise_reference.size() != unshadowed.size()) {
        return mask;
    }
    for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
        if (std::abs(luminance_of(unshadowed, pixel) - luminance_of(noise_reference, pixel)) > 4.0) { continue; }
        mask[pixel] = luminance_of(unshadowed, pixel) - luminance_of(shadowed, pixel) > 4.0;
    }
    return mask;
}

// The ShadowsDarkenSomePixels ratio says a shadow exists; this says it is the caster's, where geometry puts it.
TEST(GoldenRender, ShadowFootprintMatchesTheAnalyticCaster)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();
    scene_vars.shadows_enabled = true;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // The settings hold the way towards the Sun; the cases name the way its light travels.
    const glm::vec3 default_light = -glm::vec3(scene_vars.directional_light_direction[0],
      scene_vars.directional_light_direction[1],
      scene_vars.directional_light_direction[2]);
    // Opposite light tilts put the shadow on opposite sides of the slab; the camera moves pick each cascade.
    const std::array<ShadowRigCase, 5> cases{ {
      { "default light", glm::vec3(0.0F, 6.0F, 26.0F), default_light, glm::vec3(0.0F), 0.0F, 1 },
      { "light toward the camera",
        glm::vec3(0.0F, 6.0F, 26.0F),
        glm::vec3(0.55F, -1.0F, 0.6F),
        glm::vec3(0.0F),
        0.0F,
        1 },
      { "near camera", glm::vec3(0.0F, 6.0F, 10.0F), default_light, glm::vec3(0.0F), 0.0F, 0 },
      { "far camera", glm::vec3(0.0F, 6.0F, 44.0F), default_light, glm::vec3(0.0F), 0.0F, 2 },
      { "model moved and turned",
        glm::vec3(0.0F, 6.0F, 26.0F),
        default_light,
        glm::vec3(4.0F, 0.0F, -3.0F),
        90.0F,
        -1 },
    } };

    std::vector<ShadowAgreement> results;
    for (const ShadowRigCase &rig_case : cases) {
        SCOPED_TRACE(rig_case.name);
        harness.camera->set_camera_position(rig_case.camera_position);
        for (int axis = 0; axis < 3; ++axis) {
            scene_vars.directional_light_direction[axis] = -rig_case.light_travel[axis];
            scene_vars.model_position[axis] = rig_case.model_position[axis];
            scene_vars.model_rotation[axis] = axis == 1 ? rig_case.model_yaw_degrees : 0.0F;
        }
        scene_vars.selected_model_index = 0;
        scene_vars.model_transform_changed = true;
        harness.render_frame();
        scene_vars.model_transform_changed = false;

        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<bool> measured = measured_shadow_mask(harness, width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        ASSERT_EQ(measured.size(), static_cast<size_t>(width) * height);

        const glm::mat4 model = Kataglyphis::makeGuiModelTransform(
          std::span<const float, 3>(scene_vars.model_position), std::span<const float, 3>(scene_vars.model_rotation));
        const WorldBox slab = transformed_box(SHADOW_RIG_SLAB, model);
        const WorldBox ground_box =
          transformed_box(WorldBox{ glm::vec3(SHADOW_RIG_GROUND.x0, 0.0F, SHADOW_RIG_GROUND.z0),
                            glm::vec3(SHADOW_RIG_GROUND.x1, 0.0F, SHADOW_RIG_GROUND.z1) },
            model);
        const GroundRect ground{ ground_box.lo.y, ground_box.lo.x, ground_box.hi.x, ground_box.lo.z, ground_box.hi.z };
        const GroundShadowPrediction prediction = predict_ground_shadow(
          harness_inverse_view_projection(harness, width, height), width, height, ground, slab, rig_case.light_travel);

        // The case is only about its cascade if its predicted shadow sits there (CascadedShadowMap's splits).
        const std::vector<Kataglyphis::CascadeData> cascades =
          Kataglyphis::computeCascadeData(static_cast<uint32_t>(scene_vars.num_shadow_cascades),
            Kataglyphis::CascadeFitParams{ .cameraView = harness.camera->calculate_viewmatrix(),
              .cameraFov = harness.camera->get_fov(),
              .aspect = static_cast<float>(width) / static_cast<float>(height),
              .nearPlane = harness.camera->get_near_plane(),
              .farPlane = harness.camera->get_far_plane(),
              .lightDir = glm::normalize(rig_case.light_travel),
              .shadowDistance = scene_vars.shadow_distance,
              .splitLambda = scene_vars.cascade_split_lambda });
        std::vector<size_t> per_cascade(cascades.size() + 1U, 0U);
        for (size_t pixel = 0; pixel < prediction.pixels.size(); ++pixel) {
            if (prediction.pixels[pixel] != GroundPixel::Shadowed) { continue; }
            const float distance = glm::dot(
              prediction.world[pixel] - harness.camera->get_camera_position(), harness.camera->get_camera_direction());
            size_t index = 0;
            while (index < cascades.size() && distance >= cascades[index].splitDepth) { ++index; }
            ++per_cascade[index];
        }

        // PCF and the map's texels blur a few pixels either side of the analytic edge.
        constexpr uint32_t EDGE_BAND_PX = 6U;
        const ShadowAgreement agreement =
          compare_shadow_masks(prediction.pixels, measured, width, height, EDGE_BAND_PX);
        results.push_back(agreement);

        std::ostringstream cascade_log;
        for (size_t i = 0; i < per_cascade.size(); ++i) { cascade_log << " c" << i << "=" << per_cascade[i]; }
        GTEST_LOG_(INFO) << rig_case.name << ": compared " << agreement.compared << " px, agreement "
                         << agreement.agreement() << ", shadowed predicted " << agreement.predicted_shadowed
                         << " measured " << agreement.measured_shadowed << ", centroid predicted ("
                         << agreement.predicted_centroid.x << ", " << agreement.predicted_centroid.y << ") measured ("
                         << agreement.measured_centroid.x << ", " << agreement.measured_centroid.y
                         << "); predicted shadow per cascade:" << cascade_log.str();

        const size_t predicted_total = std::accumulate(per_cascade.begin(), per_cascade.end(), static_cast<size_t>(0));
        ASSERT_GT(predicted_total, 0U) << "The prediction puts no shadow in view; the case measures nothing.";
        if (rig_case.expected_cascade >= 0) {
            EXPECT_GT(static_cast<double>(per_cascade[static_cast<size_t>(rig_case.expected_cascade)]),
              0.6 * static_cast<double>(predicted_total))
              << "The case's shadow is not mostly in cascade " << rig_case.expected_cascade << "; move its camera.";
        }
        ASSERT_GT(agreement.predicted_shadowed, 2000U) << "Too little predicted shadow away from its edges.";
        EXPECT_GT(agreement.agreement(), 0.97) << "The rendered shadow is not where the caster and the light put it.";
        EXPECT_LT(glm::distance(agreement.predicted_centroid, agreement.measured_centroid), 8.0)
          << "The rendered shadow's centroid is off the predicted one.";
    }

    // Opposite tilts must move the shadow the way the geometry does, not merely somewhere.
    const glm::dvec2 predicted_shift = results[1].predicted_centroid - results[0].predicted_centroid;
    const glm::dvec2 measured_shift = results[1].measured_centroid - results[0].measured_centroid;
    EXPECT_GT(glm::length(predicted_shift), 20.0) << "The two tilts barely move the predicted shadow.";
    EXPECT_GT(glm::dot(predicted_shift, measured_shift), 0.9 * glm::dot(predicted_shift, predicted_shift))
      << "The shadow moved (" << measured_shift.x << ", " << measured_shift.y << ") px, the geometry says ("
      << predicted_shift.x << ", " << predicted_shift.y << ").";
}

// The receiver-plane kernel's point: a lit receiver far from any shadow stays lit under the widest filter of either sun.
TEST(GoldenRender, WidestPcfLeavesLitGroundLit)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();
    scene_vars.shadows_enabled = true;
    scene_vars.pcf_radius = MAX_PCF_RADIUS;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    struct Filter
    {
        const char *name;
        float sun_size;
        // Past the filter's widest penumbra: a sun of 10 degrees spreads it over 1.3 units of ground each way.
        uint32_t far_px;
    };
    for (const Filter &filter :
      { Filter{ "a hard sun's square", 0.0F, 16U }, Filter{ "the widest sun's disk", kMaxSunAngularSize, 64U } }) {
        SCOPED_TRACE(filter.name);
        scene_vars.directional_light_angular_size = filter.sun_size;
        uint32_t width = 0;
        uint32_t height = 0;
        scene_vars.cascaded_shadow_intensity = 0.0F;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<uint8_t> unshadowed = harness.capture_frame(width, height);
        scene_vars.cascaded_shadow_intensity = 1.0F;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<uint8_t> shadowed = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        ASSERT_EQ(unshadowed.size(), static_cast<size_t>(width) * height * 4U);
        ASSERT_EQ(shadowed.size(), unshadowed.size());

        // The settings hold the way towards the Sun; the prediction takes the way its light travels.
        const glm::vec3 light = -glm::vec3(scene_vars.directional_light_direction[0],
          scene_vars.directional_light_direction[1],
          scene_vars.directional_light_direction[2]);
        const GroundShadowPrediction prediction =
          predict_ground_shadow(harness_inverse_view_projection(harness, width, height),
            width,
            height,
            SHADOW_RIG_GROUND,
            SHADOW_RIG_SLAB,
            light);

        // Lit ground that far from any predicted shadow or non-ground pixel.
        std::vector<bool> darkened(unshadowed.size() / 4U, false);
        for (size_t pixel = 0; pixel < darkened.size(); ++pixel) {
            darkened[pixel] = luminance_of(unshadowed, pixel) - luminance_of(shadowed, pixel) >= 3.0;
        }
        std::vector<GroundPixel> lit_only = prediction.pixels;
        for (GroundPixel &kind : lit_only) {
            if (kind == GroundPixel::Shadowed) { kind = GroundPixel::NotGround; }
        }
        const ShadowAgreement far_lit = compare_shadow_masks(lit_only, darkened, width, height, filter.far_px);
        const double darkened_fraction =
          far_lit.compared > 0U ? static_cast<double>(far_lit.measured_shadowed) / static_cast<double>(far_lit.compared)
                                : 1.0;
        GTEST_LOG_(INFO) << filter.name << " at PCF radius " << MAX_PCF_RADIUS << ": " << far_lit.measured_shadowed
                         << " of " << far_lit.compared << " far-lit ground pixels darkened by 3+ levels ("
                         << darkened_fraction * 100.0 << " %)";

        ASSERT_GT(far_lit.compared, 20000U) << "Too little lit ground in view; the test measures nothing.";
        // Measured 0 % with the receiver plane; the kernel before it darkened 62 % here (gpu-golden-testing.md).
        EXPECT_LT(darkened_fraction, 0.01)
          << "the filter darkens lit ground far from any shadow: shadow acne from the kernel.";
    }
}

// Forward and deferred never match exactly, but a broken path diverges far beyond this.
TEST(GoldenRender, DeferredMatchesForwardRoughly)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = false;
    scene_vars.shadows_enabled = true;

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    uint32_t width = 0;
    uint32_t height = 0;

    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> forward = harness.capture_frame(width, height);
    ASSERT_FALSE(forward.empty()) << "Forward capture returned no pixels.";

    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> deferred = harness.capture_frame(width, height);
    ASSERT_FALSE(deferred.empty()) << "Deferred capture returned no pixels.";

    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_EQ(forward.size(), deferred.size());

    const double mean_forward = mean_luminance(forward);
    const double mean_deferred = mean_luminance(deferred);

    // Both paths must produce a non-degenerate image in the first place.
    EXPECT_GT(luminance_stddev(forward), 2.0) << "Forward frame is uniform.";
    EXPECT_GT(luminance_stddev(deferred), 2.0) << "Deferred frame is uniform.";

    // Generous on purpose: catches a broken path, not slightly different shading.
    constexpr double LUMINANCE_TOLERANCE = 60.0;
    EXPECT_NEAR(mean_deferred, mean_forward, LUMINANCE_TOLERANCE)
      << "Forward and deferred disagree far more than expected (forward " << mean_forward << ", deferred "
      << mean_deferred << "); one of the two lighting paths is likely broken.";

    // Mean luminance cannot tell forward-vs-forward from parity; absolute channel means expose a probe shader.
    const auto channel_means = [](const std::vector<uint8_t> &px, const char *label) {
        double r = 0.0;
        double g = 0.0;
        double b = 0.0;
        const auto n = static_cast<double>(px.size() / 4);
        for (size_t i = 0; i < px.size(); i += 4) {
            r += px[i];
            g += px[i + 1];
            b += px[i + 2];
        }
        GTEST_LOG_(INFO) << label << " channel means R " << r / n << " G " << g / n << " B " << b / n;
    };
    channel_means(forward, "forward");
    channel_means(deferred, "deferred");

    // Per-pixel difference separates "shade alike" from "means happen to agree"; the limit is measured.
    double abs_diff_sum = 0.0;
    for (size_t i = 0; i < forward.size(); ++i) {
        abs_diff_sum += std::abs(static_cast<int>(forward[i]) - static_cast<int>(deferred[i]));
    }
    const double mean_abs_diff = abs_diff_sum / static_cast<double>(forward.size());
    GTEST_LOG_(INFO) << "deferred-vs-forward mean abs channel diff: " << mean_abs_diff;
    constexpr double MEAN_ABS_DIFF_LIMIT = 1.0;
    EXPECT_LT(mean_abs_diff, MEAN_ABS_DIFF_LIMIT)
      << "Deferred diverges from forward per-pixel; the paths no longer shade alike.";
}

// The pixels shadows darken by more than 15 luma levels; acne alone stays under that.
static std::vector<bool> shadow_mask(const std::vector<uint8_t> &unshadowed, const std::vector<uint8_t> &shadowed)
{
    std::vector<bool> mask(unshadowed.size() / 4U);
    for (size_t pixel = 0; pixel < mask.size(); ++pixel) {
        mask[pixel] = luminance_of(unshadowed, pixel) - luminance_of(shadowed, pixel) > 15.0;
    }
    return mask;
}

static double mask_iou(const std::vector<bool> &a, const std::vector<bool> &b, uint32_t w, uint32_t h, bool flip_b)
{
    size_t both = 0;
    size_t either = 0;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const bool in_a = a[static_cast<size_t>(y) * w + x];
            const bool in_b = b[static_cast<size_t>(flip_b ? h - 1U - y : y) * w + x];
            both += (in_a && in_b) ? 1U : 0U;
            either += (in_a || in_b) ? 1U : 0U;
        }
    }
    return either > 0U ? static_cast<double>(both) / static_cast<double>(either) : 0.0;
}

// Deferred rebuilds world positions from the fullscreen uv; a mirrored rebuild puts its shadows in the other half.
TEST(GoldenRender, DeferredShadowsLandWhereForwardShadowsLand)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    auto &renderer_vars = harness.useForwardRaster();
    scene_vars.shadows_enabled = true;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    uint32_t width = 0;
    uint32_t height = 0;
    const float default_intensity = scene_vars.cascaded_shadow_intensity;
    const auto mask_for = [&](RasterizationMode mode) {
        renderer_vars.rasterizationMode = mode;
        scene_vars.cascaded_shadow_intensity = 0.0F;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<uint8_t> unshadowed = harness.capture_frame(width, height);
        scene_vars.cascaded_shadow_intensity = default_intensity;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<uint8_t> shadowed = harness.capture_frame(width, height);
        return shadow_mask(unshadowed, shadowed);
    };
    const std::vector<bool> forward = mask_for(RasterizationMode::Forward);
    const std::vector<bool> deferred = mask_for(RasterizationMode::Deferred);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(forward.size(), static_cast<size_t>(width) * height);
    ASSERT_EQ(deferred.size(), forward.size());

    const double forward_coverage =
      static_cast<double>(std::count(forward.begin(), forward.end(), true)) / static_cast<double>(forward.size());
    const double iou = mask_iou(deferred, forward, width, height, false);
    const double iou_flipped = mask_iou(deferred, forward, width, height, true);
    GTEST_LOG_(INFO) << "forward shadow coverage " << forward_coverage << ", deferred-vs-forward IoU " << iou
                     << ", against the flipped forward mask " << iou_flipped;

    ASSERT_GT(forward_coverage, 0.01) << "forward casts no measurable shadow - the comparison would be vacuous";
    ASSERT_LT(forward_coverage, 0.5) << "forward darkens most of the frame - not a shadow";
    EXPECT_GT(iou, 0.5) << "deferred shadows do not land where forward's do";
    EXPECT_GT(iou, iou_flipped + 0.25) << "deferred shadows match forward's vertical mirror at least as well";
}

// The light must scale diffuse as well as specular, or only sparse highlights respond to radiance.

namespace {

// Which renderer a punctual-light golden draws with.
enum class PunctualMode { Forward, Deferred, Raytracing, PathTracing };

struct PunctualPools
{
    size_t red = 0;
    size_t green = 0;
    bool skipped = false;
};

// What a punctual render recorded besides its pixels.
struct PunctualRenderInfo
{
    std::vector<std::string> stages;
    uint32_t width = 0;
};

// Frames the plane lit by its lights alone (the sun and its sky at zero) for `mode`; false when it cannot be captured.
bool frame_punctual_scene(EngineHarness &harness, PunctualMode mode, bool lightShadows)
{
    if (!frameCaptureAvailable(harness)) { return false; }
    const bool traced = mode == PunctualMode::Raytracing || mode == PunctualMode::PathTracing;
    if (traced && !harness.renderer->tracesRays()) { return false; }
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 7.0F));
    harness.camera->set_orientation(-90.0F, -40.0F);
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 0.0F;
    harness.settings.scene.punctual_shadows_enabled = lightShadows;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode =
      mode == PunctualMode::Deferred ? RasterizationMode::Deferred : RasterizationMode::Forward;
    renderer_vars.raytracing = mode == PunctualMode::Raytracing;
    renderer_vars.pathTracing = mode == PunctualMode::PathTracing;
    // Two short paths a pixel: the pools are thousands of pixels, so their count survives the noise.
    renderer_vars.pathTracingSamplesPerPixel = 2;
    renderer_vars.pathTracingMaxBounces = 2;
    return true;
}

// Pixels `lit` turns clearly red or green against `unlit`, the same view with no light on.
PunctualPools count_punctual_pools(const std::vector<uint8_t> &lit, const std::vector<uint8_t> &unlit)
{
    PunctualPools pools;
    EXPECT_EQ(lit.size(), unlit.size());
    if (lit.empty() || lit.size() != unlit.size()) { return pools; }
    for (size_t i = 0; i + 3 < lit.size(); i += 4) {
        const int dr = int(lit[i]) - int(unlit[i]);
        const int dg = int(lit[i + 1]) - int(unlit[i + 1]);
        const int db = int(lit[i + 2]) - int(unlit[i + 2]);
        if (dr > 60 && dr > dg + 40 && dr > db + 40) { ++pools.red; }
        if (dg > 60 && dg > dr + 40 && dg > db + 40) { ++pools.green; }
    }
    return pools;
}

// Renders `model` lit by its lights alone (the sun and its sky at zero), framed on the plane, with `mode`'s renderer.
std::vector<uint8_t> render_punctual_scene(const std::string &model,
  PunctualMode mode,
  bool &skipped,
  bool lightShadows = true,
  PunctualRenderInfo *info = nullptr)
{
    ScopedModelOverride scene(model.c_str());
    EngineHarness harness;
    if (!frame_punctual_scene(harness, mode, lightShadows)) {
        skipped = true;
        return {};
    }
    harness.render_frames(WARMUP_FRAMES + (mode == PunctualMode::PathTracing ? 12 : SETTLE_FRAMES));
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> frame = harness.capture_frame(width, height);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    if (info != nullptr) { *info = { harness.renderer->renderStageRegistry().lastRecorded(), width }; }
    return frame;
}

// Pixels the lights turn clearly red or green against the same scene with every light at zero intensity.
PunctualPools punctual_pools(PunctualMode mode)
{
    PunctualPools pools;
    const auto dark =
      write_gltf_variant(punctual_lights_model().c_str(), "kataglyphis_punctual_dark.gltf", [](nlohmann::json &gltf) {
          for (auto &light : gltf["extensions"]["KHR_lights_punctual"]["lights"]) { light["intensity"] = 0.0; }
      });
    EXPECT_TRUE(dark.has_value()) << "could not write the dark twin of " << punctual_lights_model();
    if (!dark.has_value()) { return pools; }

    const std::vector<uint8_t> lit = render_punctual_scene(punctual_lights_model(), mode, pools.skipped);
    if (pools.skipped) { return pools; }
    const std::vector<uint8_t> unlit = render_punctual_scene(dark->string(), mode, pools.skipped);
    if (pools.skipped) { return pools; }
    pools = count_punctual_pools(lit, unlit);
    GTEST_LOG_(INFO) << "punctual pools: " << pools.red << " red, " << pools.green << " green pixels";
    return pools;
}

void expect_punctual_pools(PunctualMode mode)
{
    const PunctualPools pools = punctual_pools(mode);
    if (pools.skipped) { GTEST_SKIP() << "no frame capture, or no hardware ray tracing for a traced mode"; }
    // OxidANT's punctual_lights_pool_on_plane asks 200 and 100 of a smaller frame.
    EXPECT_GT(pools.red, 200U) << "the red point light lit no pool on the plane";
    EXPECT_GT(pools.green, 100U) << "the green spot light lit no pool on the plane";
}

}// namespace

TEST(GoldenRender, PunctualLightsPoolOnThePlaneInForward)
{
    SKIP_WITHOUT_GPU();
    expect_punctual_pools(PunctualMode::Forward);
}

TEST(GoldenRender, PunctualLightsPoolOnThePlaneInDeferred)
{
    SKIP_WITHOUT_GPU();
    expect_punctual_pools(PunctualMode::Deferred);
}

TEST(GoldenRender, PunctualLightsPoolOnThePlaneWhenRaytraced)
{
    SKIP_WITHOUT_GPU();
    expect_punctual_pools(PunctualMode::Raytracing);
}

TEST(GoldenRender, PunctualLightsPoolOnThePlaneWhenPathTraced)
{
    SKIP_WITHOUT_GPU();
    expect_punctual_pools(PunctualMode::PathTracing);
}

namespace {

// Edits the fixture's lights to none, both, then the red point alone, each time moving the plane where it stands.
void expect_light_count_changes_without_a_drain(PunctualMode mode)
{
    ScopedModelOverride scene(punctual_lights_model().c_str());
    EngineHarness harness;
    if (!frame_punctual_scene(harness, mode, true)) {
        GTEST_SKIP() << "no frame capture, or no hardware ray tracing for a traced mode";
    }
    harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(harness.scene->getModelCount(), 1U);
    const std::shared_ptr<Kataglyphis::Model> model = harness.scene->get_model_list().front();
    const std::vector<Kataglyphis::PunctualLight> both = model->getPunctualLights();
    ASSERT_EQ(both.size(), 2U) << punctual_lights_model() << " no longer holds the red point and the green spot";
    std::vector<Kataglyphis::PunctualLight> red_only;
    std::copy_if(both.begin(), both.end(), std::back_inserter(red_only), [](const Kataglyphis::PunctualLight &light) {
        return light.kind == Kataglyphis::PunctualLightKind::Point;
    });
    ASSERT_EQ(red_only.size(), 1U);

    ScopedValidationErrorCounter validation_errors;
    // Each edit changes the light count and the shadowed-light count, so the cubes reallocate every time.
    const std::array<std::vector<Kataglyphis::PunctualLight>, 3> edits{ { {}, both, red_only } };
    std::array<std::vector<uint8_t>, 3> frames;
    for (std::size_t step = 0; step < edits.size(); ++step) {
        const std::uint64_t drains = harness.renderer->deviceIdleWaitCount();
        const std::uint64_t builds = harness.renderer->topLevelBuildCount();
        const auto cubes = harness.renderer->punctualShadowCubes();
        // A device without cube arrays keeps none; sampled before the move, which an early free would expire.
        const bool has_cubes = !cubes.expired();
        model->setPunctualLights(edits[step]);
        harness.settings.scene.selected_model_index = 0;
        harness.settings.scene.model_transform_changed = true;
        // render_frame split at the move: drawFrame's fence poll may then release the retired cubes legitimately.
        glfwPollEvents();
        harness.gui->render();
        harness.renderer->updateStateDueToUserInput(harness.settings, harness.feedback);
        EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "the move that changed the light count drained";
        EXPECT_GE(harness.renderer->retiredSceneResourceCount(), 1U) << "the move retired nothing behind its frames";
        if (mode == PunctualMode::Raytracing && harness.renderer->supportsHardwareRaytracing()) {
            EXPECT_EQ(harness.renderer->topLevelBuildCount(), builds + 1U) << "the move did not build the TLAS again";
        }
        if (has_cubes) {
            EXPECT_TRUE(harness.renderer->punctualShadowCubes().lock() != cubes.lock())
              << "the light count change kept the cubes this test reallocates";
            EXPECT_FALSE(cubes.expired()) << "the move freed the cubes frames in flight still sampled";
        }
        applyRendererFeedback(harness.settings, harness.feedback);
        harness.renderer->updateUniforms(harness.scene.get(), harness.camera.get(), harness.settings);
        harness.renderer->drawFrame(harness.settings, harness.feedback);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        // Every frame waits for its slot's last fence before it records, so the frames before the move end here.
        harness.render_frames(Kataglyphis::MAX_FRAME_DRAWS + 1);
        EXPECT_TRUE(cubes.expired()) << "the replaced cubes were never released";
        EXPECT_EQ(harness.renderer->retiredSceneResourceCount(), 0U) << "a retired resource outlived its frames";
        EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "the frames after the move drained";
        uint32_t width = 0;
        uint32_t height = 0;
        frames[step] = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
    }

    const PunctualPools pools_both = count_punctual_pools(frames[1], frames[0]);
    const PunctualPools pools_red = count_punctual_pools(frames[2], frames[0]);
    GTEST_LOG_(INFO) << "pools after the edits: both " << pools_both.red << " red, " << pools_both.green
                     << " green; red alone " << pools_red.red << " red, " << pools_red.green << " green";
    EXPECT_GT(pools_both.red, 200U) << "the restored red point light lit no pool on the plane";
    EXPECT_GT(pools_both.green, 100U) << "the restored green spot light lit no pool on the plane";
    EXPECT_GT(pools_red.red, 200U) << "the red point light lit no pool once the spot was removed";
    EXPECT_LT(pools_red.green * 10U, pools_both.green) << "the removed green spot light still lit its pool";
    EXPECT_EQ(validation_errors.errorCount(), 0) << "a frame read a light buffer or cube array the move replaced";
}

}// namespace

// Such a move drained the device; the refresh now retires the light buffer, cubes and TLAS behind the frames in flight.
TEST(GoldenRender, ALightCountChangeOnAMoveRetiresInsteadOfDrainingInForward)
{
    SKIP_WITHOUT_GPU();
    expect_light_count_changes_without_a_drain(PunctualMode::Forward);
}

TEST(GoldenRender, ALightCountChangeOnAMoveRetiresInsteadOfDrainingWhenRaytraced)
{
    SKIP_WITHOUT_GPU();
    expect_light_count_changes_without_a_drain(PunctualMode::Raytracing);
}

namespace {

// OxidANT's headless many_lights_rig: short lattice lights, a cluster that overflows, and optionally a range-0 one.
std::vector<Kataglyphis::PunctualLight> many_lights_rig(bool unbounded)
{
    const auto point = [](glm::vec3 position, glm::vec3 color, float range) {
        Kataglyphis::PunctualLight light;
        light.kind = Kataglyphis::PunctualLightKind::Point;
        light.color = color;
        light.intensity = 3.0F;
        light.range = range;
        light.position = position;
        return light;
    };
    std::vector<Kataglyphis::PunctualLight> lights;
    for (int i = 0; i < 64; ++i) {
        const auto column = static_cast<float>(i % 8);
        const auto row = static_cast<float>(i / 8);
        lights.push_back(point(
          glm::vec3(column - 3.5F, 0.3F, row - 3.5F), glm::vec3(0.2F + 0.1F * column, 0.2F + 0.1F * row, 0.6F), 0.45F));
    }
    for (int i = 0; i < 40; ++i) {
        const glm::vec3 offset(static_cast<float>(i % 7) * 0.05F, 0.0F, static_cast<float>(i / 7) * 0.05F);
        lights.push_back(point(glm::vec3(1.5F, 0.5F, 1.5F) + offset, glm::vec3(1.0F, 0.4F, 0.2F), 1.5F));
    }
    if (unbounded) { lights.push_back(point(glm::vec3(-2.0F, 1.5F, -2.0F), glm::vec3(0.1F, 0.1F, 0.3F), 0.0F)); }
    return lights;
}

uint32_t tiles_over(uint32_t pixels)
{ return (pixels + static_cast<uint32_t>(LIGHT_TILE_SIZE) - 1U) / static_cast<uint32_t>(LIGHT_TILE_SIZE); }

// Pixels where any channel of `a` and `b` parts by more than half precision explains.
size_t hdr_pixels_apart(const std::vector<float> &a, const std::vector<float> &b, float tolerance)
{
    EXPECT_EQ(a.size(), b.size());
    if (a.size() != b.size()) { return a.size() / 4U + 1U; }
    size_t apart = 0;
    for (size_t pixel = 0; pixel + 3 < a.size(); pixel += 4) {
        for (size_t channel = 0; channel < 3; ++channel) {
            const float x = a[pixel + channel];
            const float y = b[pixel + channel];
            if (std::abs(x - y) > tolerance * std::max(1.0F, std::abs(x))) {
                ++apart;
                break;
            }
        }
    }
    return apart;
}

void apply_model_change(EngineHarness &harness)
{
    harness.settings.scene.selected_model_index = 0;
    harness.settings.scene.model_transform_changed = true;
    harness.render_frame();
    harness.settings.scene.model_transform_changed = false;
}

struct TiledFrame
{
    std::vector<float> radiance;
    Kataglyphis::TileLightStats stats;
    vk::Extent2D scene{};
};

// The frame `settle` frames after the switch, its grid and the scene extent it was binned over.
TiledFrame capture_tiled_frame(EngineHarness &harness, bool untiled, int settle)
{
    harness.renderer->forceUntiledPunctualLightsForTesting(untiled);
    harness.render_frames(settle);
    TiledFrame frame;
    uint32_t width = 0;
    uint32_t height = 0;
    frame.radiance = harness.capture_hdr_frame(width, height);
    frame.stats = harness.renderer->tileLightStats();
    frame.scene = harness.renderer->sceneExtent();
    harness.renderer->forceUntiledPunctualLightsForTesting(false);
    return frame;
}

// The frame `settle` frames after its grid uploads listing no light while its tile counts stay.
TiledFrame capture_blanked_frame(EngineHarness &harness, int settle)
{
    harness.renderer->blankTileLightListsForTesting(true);
    TiledFrame frame = capture_tiled_frame(harness, false, settle);
    harness.renderer->blankTileLightListsForTesting(false);
    return frame;
}

std::vector<float> decode_half_rgba(const std::vector<uint8_t> &raw)
{
    std::vector<float> rgba(raw.size() / 2U);
    for (size_t i = 0; i < rgba.size(); ++i) {
        rgba[i] = glm::unpackHalf1x16(static_cast<uint16_t>(raw[2U * i] | (raw[2U * i + 1U] << 8U)));
    }
    return rgba;
}

// One frame whose updateUniforms runs at the old scale and whose drawFrame applies `scale`, as a feedback change does.
TiledFrame capture_frame_rescaled_in_draw(EngineHarness &harness, bool untiled, float scale)
{
    harness.renderer->forceUntiledPunctualLightsForTesting(untiled);
    glfwPollEvents();
    harness.gui->render();
    harness.renderer->updateStateDueToUserInput(harness.settings, harness.feedback);
    applyRendererFeedback(harness.settings, harness.feedback);
    harness.renderer->updateUniforms(harness.scene.get(), harness.camera.get(), harness.settings);
    const vk::Extent2D before = harness.renderer->sceneExtent();
    harness.settings.renderer.render_scale = scale;
    harness.renderer->requestHdrCapture();
    harness.renderer->drawFrame(harness.settings, harness.feedback);
    TiledFrame frame;
    uint32_t width = 0;
    uint32_t height = 0;
    frame.radiance = decode_half_rgba(harness.renderer->takeCapturedHdrFrame(width, height));
    frame.stats = harness.renderer->tileLightStats();
    frame.scene = harness.renderer->sceneExtent();
    harness.renderer->forceUntiledPunctualLightsForTesting(false);
    EXPECT_NE(frame.scene.width, before.width) << "the scale changed before updateUniforms ran";
    return frame;
}

// The tiled frame against the all-lights loop: the grid in use over this frame's scene extent, and the same radiance.
void expect_tiling_matches(const TiledFrame &tiled, const TiledFrame &untiled, bool unbounded)
{
    EXPECT_EQ(tiled.stats.tilesX, tiles_over(tiled.scene.width)) << "the grid was binned over another extent";
    EXPECT_EQ(tiled.stats.tilesY, tiles_over(tiled.scene.height)) << "the grid was binned over another extent";
    EXPECT_GT(tiled.stats.overflowing, 0U) << "the cluster overflowed no tile";
    EXPECT_GT(tiled.stats.listing, 0U) << "no tile lists its lights";
    if (unbounded) {
        EXPECT_EQ(tiled.stats.empty, 0U) << "a tile left out the light without a range";
    } else {
        EXPECT_GT(tiled.stats.empty, 0U) << "no tile is empty, so the lists cut nothing";
    }
    EXPECT_EQ(untiled.stats.tilesX, 0U) << "the reference frame still binned";
    // Half floats: 1e-3 of the value is one ulp of rounding a different summation order could cost.
    EXPECT_EQ(hdr_pixels_apart(tiled.radiance, untiled.radiance, 1e-3F), 0U)
      << "the tiled frame shades other lights than the all-lights loop";
}

// Each way the grid could go stale: a moved model, the docks at half scale, a rescale's first frame, no range.
void expect_tiled_lights_match_every_light(PunctualMode mode)
{
    ScopedModelOverride scene(punctual_lights_model().c_str());
    EngineHarness harness;
    if (!frame_punctual_scene(harness, mode, false)) { GTEST_SKIP() << "no frame capture"; }
    harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(harness.scene->getModelCount(), 1U);
    const std::shared_ptr<Kataglyphis::Model> model = harness.scene->get_model_list().front();
    ScopedValidationErrorCounter validation_errors;

    model->setPunctualLights({});
    apply_model_change(harness);
    const TiledFrame dark = capture_tiled_frame(harness, false, SETTLE_FRAMES);
    EXPECT_EQ(dark.stats.tilesX, 0U) << "a frame without lights binned a grid";

    model->setPunctualLights(many_lights_rig(false));
    apply_model_change(harness);
    {
        SCOPED_TRACE("the plain view");
        const TiledFrame tiled = capture_tiled_frame(harness, false, SETTLE_FRAMES);
        expect_tiling_matches(tiled, capture_tiled_frame(harness, true, SETTLE_FRAMES), false);
        EXPECT_GT(hdr_pixels_apart(tiled.radiance, dark.radiance, 0.05F), 500U) << "the lights lit almost nothing";
        const TiledFrame blanked = capture_blanked_frame(harness, SETTLE_FRAMES);
        EXPECT_EQ(blanked.stats.tilesX, tiled.stats.tilesX) << "the blanked frame did not bin";
        EXPECT_EQ(hdr_pixels_apart(blanked.radiance, dark.radiance, 0.05F), 0U)
          << "a grid listing no light still lit the frame, so the shader skips the grid or lightTiles";
    }
    {
        SCOPED_TRACE("a moved model");
        harness.settings.scene.model_position[0] = 0.6F;
        harness.settings.scene.model_position[2] = -0.4F;
        apply_model_change(harness);
        const TiledFrame tiled = capture_tiled_frame(harness, false, SETTLE_FRAMES);
        expect_tiling_matches(tiled, capture_tiled_frame(harness, true, SETTLE_FRAMES), false);
    }
    {
        SCOPED_TRACE("the docked editor at half scale");
        harness.gui->setOverlayVisible(true);
        harness.settings.renderer.render_scale = 0.5F;
        const TiledFrame tiled = capture_tiled_frame(harness, false, SETTLE_FRAMES);
        expect_tiling_matches(tiled, capture_tiled_frame(harness, true, SETTLE_FRAMES), false);
        EXPECT_LT(tiled.scene.width, harness.renderer->outputExtent().width) << "the scale did not shrink the scene";
    }
    {
        SCOPED_TRACE("the first frame after a rescale inside drawFrame");
        // A bin in updateUniforms would cover the 0.5 extent while this frame draws at 0.75.
        const TiledFrame tiled = capture_frame_rescaled_in_draw(harness, false, 0.75F);
        harness.settings.renderer.render_scale = 0.5F;
        harness.renderer->forceUntiledPunctualLightsForTesting(true);
        harness.render_frames(SETTLE_FRAMES);
        const TiledFrame untiled = capture_frame_rescaled_in_draw(harness, true, 0.75F);
        expect_tiling_matches(tiled, untiled, false);
    }
    {
        SCOPED_TRACE("a light without a range");
        harness.gui->setOverlayVisible(false);
        harness.settings.renderer.render_scale = 1.0F;
        model->setPunctualLights(many_lights_rig(true));
        apply_model_change(harness);
        const TiledFrame tiled = capture_tiled_frame(harness, false, SETTLE_FRAMES);
        expect_tiling_matches(tiled, capture_tiled_frame(harness, true, SETTLE_FRAMES), true);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "a frame read a tile buffer the grid replaced";
}

}// namespace

// OxidANT's headless tiled_lights_match_the_all_lights_loop is the twin: the grid may cut lights, never light.
TEST(GoldenRender, TiledPunctualLightsMatchEveryLightInForward)
{
    SKIP_WITHOUT_GPU();
    expect_tiled_lights_match_every_light(PunctualMode::Forward);
}

TEST(GoldenRender, TiledPunctualLightsMatchEveryLightInDeferred)
{
    SKIP_WITHOUT_GPU();
    expect_tiled_lights_match_every_light(PunctualMode::Deferred);
}

// AssetANT's LanternMarket, 193 lights of short range over a night market: what the grid is for, in a whole scene.
TEST(GoldenRender, TheLanternMarketsTilesShadeAsEveryLight)
{
    SKIP_WITHOUT_GPU();
    const std::string market = sceneConfig::resolveModelPath("Models/LanternMarket/LanternMarket.glb");
    if (!std::filesystem::exists(market)) { GTEST_SKIP() << "the LanternMarket is not fetched"; }
    ScopedModelOverride scene(market.c_str());
    EngineHarness harness;
    if (!frame_punctual_scene(harness, PunctualMode::Forward, false)) { GTEST_SKIP() << "no frame capture"; }
    harness.resize_window(WINDOW_WIDTH / 2, WINDOW_HEIGHT / 2);
    harness.settings.scene.skybox_enabled = false;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.scene->packPunctualLights().front().x, 4.0F * static_cast<float>(MAX_LIGHTS_PER_TILE));
    // The file's "Overview" camera.
    harness.camera->set_camera_position(glm::vec3(-15.5F, 9.5F, 10.5F));
    harness.camera->set_orientation(-38.4F, -24.9F);
    ScopedValidationErrorCounter validation_errors;
    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        SCOPED_TRACE(path == RasterizationMode::Deferred ? "deferred" : "forward");
        harness.settings.renderer.rasterizationMode = path;
        const TiledFrame tiled = capture_tiled_frame(harness, false, SETTLE_FRAMES);
        const TiledFrame untiled = capture_tiled_frame(harness, true, SETTLE_FRAMES);
        const TiledFrame dark = capture_blanked_frame(harness, SETTLE_FRAMES);
        GTEST_LOG_(INFO) << tiled.stats.listing << " tiles list lights, " << tiled.stats.empty << " are empty, "
                         << tiled.stats.overflowing << " overflow";
        EXPECT_GT(tiled.stats.listing, tiled.stats.overflowing) << "most tiles hold more lights than they can list";
        EXPECT_GT(tiled.stats.overflowing, 0U) << "no tile holds more lights than it lists";
        EXPECT_EQ(untiled.stats.tilesX, 0U) << "the reference frame still binned";
        EXPECT_EQ(hdr_pixels_apart(tiled.radiance, untiled.radiance, 1e-3F), 0U)
          << "the tiled frame shades other lights than the all-lights loop";
        EXPECT_GT(hdr_pixels_apart(tiled.radiance, dark.radiance, 0.05F), 500U) << "the lights lit almost nothing";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0);
}

namespace {

// The Sun directional_light.gltf names: towards it, the opposite of its node's -Z (0.6, -0.48, 0.64), and its colour.
constexpr std::array<float, 3> kFixtureSunDirection{ -0.6F, 0.48F, -0.64F };
constexpr std::array<float, 3> kFixtureSunColor{ 1.0F, 0.7F, 0.4F };

struct SunScene
{
    std::vector<uint8_t> frame;
    GUISceneSharedVars after;
    bool skipped = false;
};

// A forward frame of `model` framed on its plane, and the editor's scene settings once it drew.
SunScene render_sun_scene(const std::string &model, bool setTheFixtureSunByHand)
{
    SunScene result;
    ScopedModelOverride scene(model.c_str());
    EngineHarness harness;
    if (!frameCaptureAvailable(harness)) {
        result.skipped = true;
        return result;
    }
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 7.0F));
    harness.camera->set_orientation(-90.0F, -40.0F);
    if (setTheFixtureSunByHand) {
        auto &vars = harness.settings.scene;
        std::copy(
          kFixtureSunDirection.begin(), kFixtureSunDirection.end(), std::begin(vars.directional_light_direction));
        std::copy(kFixtureSunColor.begin(), kFixtureSunColor.end(), std::begin(vars.directional_light_color));
    }
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);
    uint32_t width = 0;
    uint32_t height = 0;
    result.frame = harness.capture_frame(width, height);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    result.after = harness.settings.scene;
    return result;
}

}// namespace

// Shaded as a punctual light, the Colosseum's 4098 lx sun added an unattenuated second sun that drew the frame white.
TEST(GoldenRender, AGltfDirectionalLightBecomesTheSunInsteadOfAPunctualLight)
{
    SKIP_WITHOUT_GPU();
    const auto sunless = write_gltf_variant(DIRECTIONAL_LIGHT_MODEL,
      "kataglyphis_sunless.gltf",
      [](nlohmann::json &gltf) { gltf["nodes"][1].erase("extensions"); });
    ASSERT_TRUE(sunless.has_value()) << "could not write the sunless twin of " << DIRECTIONAL_LIGHT_MODEL;

    const SunScene adopted = render_sun_scene(DIRECTIONAL_LIGHT_MODEL, false);
    if (adopted.skipped) { GTEST_SKIP() << "frame capture is unsupported here"; }
    for (std::size_t axis = 0; axis < 3U; ++axis) {
        EXPECT_NEAR(adopted.after.directional_light_direction[axis], kFixtureSunDirection[axis], 1e-4F)
          << "the editor's Sun did not take the file's direction, axis " << axis;
        EXPECT_NEAR(adopted.after.directional_light_color[axis], kFixtureSunColor[axis], 1e-5F)
          << "the editor's Sun did not take the file's colour, channel " << axis;
    }
    EXPECT_FLOAT_EQ(adopted.after.directional_light_radiance, GUISceneSharedVars{}.directional_light_radiance)
      << "the file's lux replaced the editor's radiance";

    // The twin draws no light of its own; the editor's Sun, set to the file's by hand, must light it alike.
    const SunScene reference = render_sun_scene(sunless->string(), true);
    ASSERT_FALSE(adopted.frame.empty());
    ASSERT_EQ(adopted.frame.size(), reference.frame.size());
    const size_t pixels = adopted.frame.size() / 4U;
    size_t differing = 0;
    for (size_t pixel = 0; pixel < pixels; ++pixel) {
        if (channel_delta(adopted.frame, reference.frame, pixel) > 8) { ++differing; }
    }
    GTEST_LOG_(INFO) << "file Sun against the hand-set one: " << differing << " of " << pixels
                     << " pixels differ by more than 8";
    EXPECT_LT(differing, pixels / 1000U)
      << "the file's directional light still reaches the frame as a light of its own, or its Sun was not adopted";
}

namespace {

struct PunctualShadowCounts
{
    // Pixels of the red pool, and of them how many the card's shadow darkens.
    size_t redPool = 0;
    size_t darkened = 0;
    size_t darkenedLeftOfCentre = 0;
    // Pixels whose green the cube shadows dim: the spot light's pool has no occluder, so acne would show here.
    size_t greenDimmed = 0;
    size_t greenPool = 0;
    bool skipped = false;
};

// point_light.gltf with a 0.8-unit card halfway between the red point light and the plane.
PunctualShadowCounts punctual_shadow_counts(PunctualMode mode)
{
    PunctualShadowCounts counts;
    const auto carded =
      write_gltf_variant(punctual_lights_model().c_str(), "kataglyphis_punctual_card.gltf", [](nlohmann::json &gltf) {
          gltf["scenes"][0]["nodes"].push_back(gltf["nodes"].size());
          gltf["nodes"].push_back(
            { { "mesh", 0 }, { "translation", { -1.2, 0.5, 0.0 } }, { "scale", { 0.1, 1.0, 0.1 } } });
      });
    EXPECT_TRUE(carded.has_value()) << "could not write the carded twin of " << punctual_lights_model();
    if (!carded.has_value()) { return counts; }

    PunctualRenderInfo with_shadows;
    PunctualRenderInfo without_shadows;
    const std::vector<uint8_t> on = render_punctual_scene(carded->string(), mode, counts.skipped, true, &with_shadows);
    if (counts.skipped) { return counts; }
    const std::vector<uint8_t> off =
      render_punctual_scene(carded->string(), mode, counts.skipped, false, &without_shadows);
    const auto recorded = [](const PunctualRenderInfo &info) {
        return std::find(info.stages.begin(), info.stages.end(), "punctual_shadows") != info.stages.end();
    };
    EXPECT_TRUE(recorded(with_shadows)) << "the punctual_shadows stage did not record with two shadowed lights";
    EXPECT_FALSE(recorded(without_shadows)) << "the punctual_shadows stage recorded with the light shadows off";
    EXPECT_EQ(on.size(), off.size());
    if (on.empty() || on.size() != off.size() || with_shadows.width == 0) { return counts; }

    const size_t width = with_shadows.width;
    for (size_t i = 0; i + 3 < off.size(); i += 4) {
        const int r = off[i];
        const int g = off[i + 1];
        const int b = off[i + 2];
        if (r > 60 && r > g + 40 && r > b + 40) { ++counts.redPool; }
        if (r - int(on[i]) > 40) {
            ++counts.darkened;
            if ((i / 4) % width < width / 2) { ++counts.darkenedLeftOfCentre; }
        }
        // Only inside the green pool: the red light's own green is dimmed by the card's shadow too.
        if (g > 60 && g > r + 40 && g > b + 40) {
            ++counts.greenPool;
            if (g - int(on[i + 1]) > 20) { ++counts.greenDimmed; }
        }
    }
    GTEST_LOG_(INFO) << "punctual shadow: " << counts.darkened << " of " << counts.redPool << " red px darkened ("
                     << counts.darkenedLeftOfCentre << " left of centre), " << counts.greenDimmed << " of "
                     << counts.greenPool << " green px dimmed";
    return counts;
}

void expect_punctual_shadow(PunctualMode mode)
{
    const PunctualShadowCounts counts = punctual_shadow_counts(mode);
    if (counts.skipped) { GTEST_SKIP() << "no frame capture"; }
    EXPECT_GT(counts.darkened, 400U) << "the card casts no shadow from the point light onto the plane";
    EXPECT_LT(counts.darkened * 2, counts.redPool) << "the shadow darkens most of the red pool: the cube leaks shadow";
    EXPECT_GT(counts.darkenedLeftOfCentre * 10, counts.darkened * 9)
      << "the shadow is not under the card, which sits left of the camera";
    EXPECT_GT(counts.greenPool, 100U) << "the green spot light lit no pool";
    EXPECT_LT(counts.greenDimmed * 50, counts.greenPool) << "the unoccluded spot light's pool shadows itself (acne)";
}

}// namespace

// A card between the red point light and the plane must shadow the plane, and the open spot light must not.
TEST(GoldenRender, PunctualLightShadowsTheCardOntoThePlaneInForward)
{
    SKIP_WITHOUT_GPU();
    expect_punctual_shadow(PunctualMode::Forward);
}

TEST(GoldenRender, PunctualLightShadowsTheCardOntoThePlaneInDeferred)
{
    SKIP_WITHOUT_GPU();
    expect_punctual_shadow(PunctualMode::Deferred);
}

TEST(GoldenRender, ForwardLightingRespondsToTheDirectionalLight)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();
    // The sun alone: the sky, which TheSkyLightsShadowedGround* checks, lit the radiance-0 crop to a mean of 70.5.
    scene_vars.directional_light_ambient = 0.0F;
    // The switched-off sky's navy marks the sky pixels, which the crop's means leave out: no light reaches them.
    scene_vars.skybox_enabled = false;
    harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> lit = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_FALSE(lit.empty());

    scene_vars.directional_light_radiance = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> unlit = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(lit.size(), unlit.size());

    const double response = swung_fraction(lit, unlit, width, height, panel_free_crop(width, height));

    // Specular swings many pixels, so an unlit geometry mean catches a light-blind diffuse; the sky alone read 29.8.
    size_t geometry_pixels = 0;
    const auto crop_mean_luminance = [&geometry_pixels](const std::vector<uint8_t> &rgba, uint32_t w, uint32_t h) {
        const uint32_t x0 = (w * 18U) / 25U;
        const uint32_t x1 = (w * 49U) / 50U;
        const uint32_t y0 = h / 20U;
        const uint32_t y1 = (h * 19U) / 20U;
        double sum = 0.0;
        size_t count = 0;
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = x0; x < x1; ++x) {
                const size_t pixel = static_cast<size_t>(y) * w + x;
                if (is_disabled_sky(rgba, pixel)) { continue; }
                sum += luminance_of(rgba, pixel);
                ++count;
            }
        }
        geometry_pixels = count;
        return count > 0U ? sum / static_cast<double>(count) : 0.0;
    };
    const double unlit_luma = crop_mean_luminance(unlit, width, height);
    const double lit_luma = crop_mean_luminance(lit, width, height);
    GTEST_LOG_(INFO) << "forward lit-vs-unlit swung-pixel fraction (panel-free crop): " << response
                     << ", lit crop mean luminance: " << lit_luma << ", unlit crop mean luminance: " << unlit_luma
                     << " over " << geometry_pixels << " geometry px";
    ASSERT_GT(geometry_pixels, 20000U) << "Too little geometry in the crop; the test measures nothing.";

    EXPECT_LT(unlit_luma, 30.0) << "The scene stays lit with the directional light at zero radiance - "
                                   "the light factors are not reaching the diffuse term.";

    // Vacuous alone; a cheap sanity floor.
    EXPECT_GT(response, 0.05) << "Forward lighting did not respond to the directional light radiance.";
}

namespace {

// The rig in a mode, sun only: what the predicted shadow's core and the lit ground hold in linear radiance.
struct RigShadowFrame
{
    std::vector<float> radiance;
    GroundShadowPrediction prediction;
    std::vector<bool> core;
    uint32_t width = 0;
    uint32_t height = 0;
};

RigShadowFrame capture_rig_shadow(EngineHarness &harness, int frames)
{
    RigShadowFrame frame;
    harness.render_frames(frames);
    frame.radiance = harness.capture_hdr_frame(frame.width, frame.height);
    if (harness.renderer->hasDeviceLost() || frame.radiance.empty()) { return frame; }
    const auto &towards = harness.settings.scene.directional_light_direction;
    frame.prediction = predict_ground_shadow(harness_inverse_view_projection(harness, frame.width, frame.height),
      frame.width,
      frame.height,
      SHADOW_RIG_GROUND,
      SHADOW_RIG_SLAB,
      Kataglyphis::sunTravelDirection(glm::vec3(towards[0], towards[1], towards[2])));
    // Past the widest PCF footprint and a cascade texel either side of the analytic edge.
    constexpr uint32_t CORE_BAND_PX = 6U;
    frame.core = shadow_core(frame.prediction.pixels, frame.width, frame.height, CORE_BAND_PX);
    return frame;
}

float brightest_channel(const std::vector<float> &radiance, size_t pixel)
{ return std::max({ radiance[pixel * 4U], radiance[pixel * 4U + 1U], radiance[pixel * 4U + 2U] }); }

// At Ambient 0 the sun is the rig's only light, so a core texel above this lets the sun through.
constexpr float SUN_IN_THE_SHADOW = 1e-3F;

// The rig with its slab as a 25 %-opaque BLEND material (OBJ d below 1), the ground OPAQUE.
std::optional<std::filesystem::path> write_blend_slab_rig(const std::filesystem::path &dir)
{
    std::ifstream in(sceneConfig::resolveModelPath(SHADOW_RIG_MODEL));
    if (!in.is_open() || dir.empty()) { return std::nullopt; }
    std::ostringstream obj;
    obj << "mtllib blend_slab_rig.mtl\n";
    std::string line;
    int faces = 0;
    while (std::getline(in, line)) {
        if (line.starts_with("f ")) {
            // The first face is the ground, the six after it the slab.
            if (faces == 0) { obj << "usemtl ground\n"; }
            if (faces == 1) { obj << "usemtl glass\n"; }
            ++faces;
        }
        obj << line << '\n';
    }
    const std::filesystem::path path = dir / "blend_slab_rig.obj";
    std::ofstream(path) << obj.str();
    std::ofstream(dir / "blend_slab_rig.mtl") << "newmtl ground\nKd 0.8 0.8 0.8\n\n"
                                                 "newmtl glass\nKd 0.8 0.8 0.8\nd 0.25\n";
    if (faces != 7) { return std::nullopt; }
    return path;
}

}// namespace

// Owner rule 2026-11-19: a BLEND material casts the opaque shadow in every mode, raster and traced alike.
TEST(GoldenRender, BlendSlabCastsAnOpaqueShadowInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const Kataglyphis::TestSupport::ScopedTempDir dir("blend-slab-rig");
    const auto rig = write_blend_slab_rig(dir.path());
    ASSERT_TRUE(rig.has_value()) << "could not write the BLEND twin of " << SHADOW_RIG_MODEL;
    const std::string rig_path = rig->string();
    const ScopedModelOverride use_rig(rig_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = true;
    // The whole sun leaves the shadow, and no sky fills it: a texel the slab shades holds no light at all.
    scene_vars.cascaded_shadow_intensity = 1.0F;
    scene_vars.directional_light_ambient = 0.0F;
    // One segment: the hit and its sun ray, no bounce that could carry light into the shadow.
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    ASSERT_EQ(harness.scene->getModelCount(), 1U) << rig_path << " did not load";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool pathTracing;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false, false },
        Mode{ "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(Mode{ "path traced", RasterizationMode::Forward, false, true });
    }
    for (const Mode &mode : modes) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        const RigShadowFrame frame =
          capture_rig_shadow(harness, mode.pathTracing ? path_traced_history(4, 2) : SETTLE_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        ASSERT_EQ(frame.radiance.size(), static_cast<size_t>(frame.width) * frame.height * 4U);

        size_t core_pixels = 0;
        size_t sunlit_core = 0;
        double lit_sum = 0.0;
        size_t lit_pixels = 0;
        for (size_t pixel = 0; pixel < frame.core.size(); ++pixel) {
            if (frame.core[pixel]) {
                ++core_pixels;
                if (brightest_channel(frame.radiance, pixel) > SUN_IN_THE_SHADOW) { ++sunlit_core; }
            } else if (frame.prediction.pixels[pixel] == GroundPixel::Lit) {
                lit_sum += static_cast<double>(brightest_channel(frame.radiance, pixel));
                ++lit_pixels;
            }
        }
        const double lit_mean = lit_pixels > 0U ? lit_sum / static_cast<double>(lit_pixels) : 0.0;
        GTEST_LOG_(INFO) << mode.name << ": " << sunlit_core << " of " << core_pixels
                         << " core shadow px let the sun through; lit ground " << lit_mean << " over " << lit_pixels
                         << " px";
        ASSERT_GT(core_pixels, 2000U) << "Too little shadow in view; the test measures nothing.";
        EXPECT_GT(lit_mean, 0.05) << "the sun lights no ground, so a dark core proves nothing";
        EXPECT_LT(sunlit_core * 200U, core_pixels) << "the BLEND slab casts no opaque shadow";
    }
}

namespace {

// What a card added over the rig did to the cascades: its shadow's pixels and summed darkening, the alpha-tested draws.
struct CardShadow
{
    size_t pixels = 0;
    double darkening = 0.0;
    unsigned int alphaTested = 0;
};

// Darkened by the card at shadow intensity 1 and untouched by it at 0: its shadow, never the card itself.
std::optional<CardShadow> measure_card_shadow(const std::string &card, bool traced = false)
{
    const ScopedModelOverride use_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    if (!frameCaptureAvailable(harness)) { return std::nullopt; }
    auto &renderer_vars = harness.useForwardRaster();
    if (traced) {
        if (!harness.renderer->supportsHardwareRaytracing()) { return std::nullopt; }
        renderer_vars.rasterizationMode = RasterizationMode::Deferred;
        renderer_vars.traced_shadows = true;
    }
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = true;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture_at = [&](float intensity) {
        scene_vars.cascaded_shadow_intensity = intensity;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    const std::vector<uint8_t> before_lit = capture_at(0.0F);
    const std::vector<uint8_t> before_shadowed = capture_at(1.0F);
    if (!harness.renderer->addModel(card, panel_free_card_placement()).has_value()) { return std::nullopt; }
    const std::vector<uint8_t> after_shadowed = capture_at(1.0F);
    CardShadow shadow;
    shadow.alphaTested = harness.renderer->cascadeCastersAlphaTested();
    const std::vector<uint8_t> after_lit = capture_at(0.0F);
    if (harness.renderer->hasDeviceLost() || before_lit.empty() || after_lit.size() != before_lit.size()
        || before_shadowed.size() != before_lit.size() || after_shadowed.size() != before_lit.size()) {
        return std::nullopt;
    }

    // A sum, not a count: PCF spreads the checkerboard's shadowed cells over the lit ones between them.
    constexpr double CHANGE_THRESHOLD = 4.0;
    for (size_t pixel = 0; pixel < before_lit.size() / 4U; ++pixel) {
        const double darkened = luminance_of(before_shadowed, pixel) - luminance_of(after_shadowed, pixel);
        if (darkened > 1.0 && channel_delta(before_lit, after_lit, pixel) <= CHANGE_THRESHOLD) {
            shadow.pixels += darkened > CHANGE_THRESHOLD ? 1U : 0U;
            shadow.darkening += darkened;
        }
    }
    return shadow;
}

}// namespace

// Only a MASK caster takes the alpha-test pipeline; the rest draw depth only, and the cut-out still reaches the shadow.
TEST(GoldenRender, MaskCardCastsItsCutoutIntoTheCascades)
{
    SKIP_WITHOUT_GPU();

    const auto opaque_card =
      write_gltf_variant(MASK_CARD_MODEL, "kataglyphis_opaque_shadow_card.gltf", [](nlohmann::json &gltf) {
          gltf["materials"][0].erase("alphaMode");
          gltf["materials"][0].erase("alphaCutoff");
      });
    ASSERT_TRUE(opaque_card.has_value()) << "could not write the OPAQUE twin of " << MASK_CARD_MODEL;

    const std::optional<CardShadow> masked = measure_card_shadow(sceneConfig::resolveModelPath(MASK_CARD_MODEL));
    if (!masked.has_value()) { GTEST_SKIP() << "frame capture is unsupported here, or the card did not load"; }
    const std::optional<CardShadow> opaque = measure_card_shadow(opaque_card->path().string());
    ASSERT_TRUE(opaque.has_value()) << "the OPAQUE twin did not render";

    GTEST_LOG_(INFO) << "card shadow: MASK " << masked->pixels << " px darkened by " << masked->darkening << ", OPAQUE "
                     << opaque->pixels << " px by " << opaque->darkening << "; alpha-tested casters "
                     << masked->alphaTested << " and " << opaque->alphaTested;
    EXPECT_EQ(masked->alphaTested, 1U) << "the MASK card did not take the alpha-test pipeline";
    EXPECT_EQ(opaque->alphaTested, 0U) << "an OPAQUE caster took the alpha-test pipeline";
    ASSERT_GT(opaque->pixels, 300U) << "the OPAQUE card's shadow is not in view; the test measures nothing";

    // A solid quad's ratio is 1; the half-cut checkerboard's, blurred and display-encoded, measured 0.19 on llvmpipe.
    const double ratio = masked->darkening / opaque->darkening;
    EXPECT_GT(ratio, 0.05) << "the MASK card casts next to no shadow: its cut-out discards every texel";
    EXPECT_LT(ratio, 0.6) << "the MASK card casts its solid quad: the shadow pass skipped its alpha test";
}

// The rays to the sun ask the material where they meet a MASK surface, as the cascades' alpha test does.
TEST(GoldenRender, MaskCardCastsItsCutoutIntoTracedShadows)
{
    SKIP_WITHOUT_GPU();

    const auto opaque_card =
      write_gltf_variant(MASK_CARD_MODEL, "kataglyphis_opaque_shadow_card.gltf", [](nlohmann::json &gltf) {
          gltf["materials"][0].erase("alphaMode");
          gltf["materials"][0].erase("alphaCutoff");
      });
    ASSERT_TRUE(opaque_card.has_value()) << "could not write the OPAQUE twin of " << MASK_CARD_MODEL;
    const std::optional<CardShadow> masked = measure_card_shadow(sceneConfig::resolveModelPath(MASK_CARD_MODEL), true);
    if (!masked.has_value()) {
        GTEST_SKIP() << "frame capture or ray tracing is unsupported, or the card did not load";
    }
    const std::optional<CardShadow> opaque = measure_card_shadow(opaque_card->path().string(), true);
    ASSERT_TRUE(opaque.has_value()) << "the OPAQUE twin did not render";
    ASSERT_GT(opaque->pixels, 300U) << "the OPAQUE card's shadow is not in view; the test measures nothing";

    // The checkerboard cuts half of the card out, and a sun without a size leaves its cells sharp.
    const double ratio = masked->darkening / opaque->darkening;
    GTEST_LOG_(INFO) << "traced card shadow: MASK " << masked->pixels << " px darkened by " << masked->darkening
                     << ", OPAQUE " << opaque->pixels << " px by " << opaque->darkening << ", ratio " << ratio;
    EXPECT_GT(ratio, 0.35) << "rays miss what the MASK card keeps";
    EXPECT_LT(ratio, 0.65) << "rays meet what the MASK card cuts out";
}

namespace {

// What a card laid between the red point light and the plane did to the red pool, and the alpha-tested cube draws.
struct PunctualCardShadow
{
    size_t pixels = 0;
    double darkening = 0.0;
    unsigned int alphaTested = 0;
};

// The red the cube shadows take from pixels the card leaves unchanged in view: its shadow, never the card itself.
std::optional<PunctualCardShadow> measure_punctual_card_shadow(const std::string &card)
{
    const std::string lit_scene = punctual_lights_model();
    const ScopedModelOverride scene(lit_scene.c_str());
    EngineHarness harness;
    if (!frame_punctual_scene(harness, PunctualMode::Forward, false)) { return std::nullopt; }
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture_with = [&](bool lightShadows) {
        harness.settings.scene.punctual_shadows_enabled = lightShadows;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    const std::vector<uint8_t> bare = capture_with(false);
    // Flat, halfway between the red point light at (-1.2, 1, 0) and the plane, so its shadow doubles in size.
    const glm::mat4 flat_under_the_light =
      glm::translate(glm::mat4(1.0F), glm::vec3(-1.2F, 0.5F, 0.0F))
      * glm::rotate(glm::mat4(1.0F), glm::radians(-90.0F), glm::vec3(1.0F, 0.0F, 0.0F))
      * glm::scale(glm::mat4(1.0F), glm::vec3(0.8F));
    if (!harness.renderer->addModel(card, flat_under_the_light).has_value()) { return std::nullopt; }
    const std::vector<uint8_t> unshadowed = capture_with(false);
    const std::vector<uint8_t> shadowed = capture_with(true);
    PunctualCardShadow shadow;
    shadow.alphaTested = harness.renderer->punctualCastersAlphaTested();
    if (harness.renderer->hasDeviceLost() || bare.empty() || unshadowed.size() != bare.size()
        || shadowed.size() != bare.size()) {
        return std::nullopt;
    }

    // A sum, not a count: the cube's 2x2 PCF spreads the shadowed cells over the lit ones between them.
    constexpr int CHANGE_THRESHOLD = 4;
    for (size_t pixel = 0; pixel < bare.size() / 4U; ++pixel) {
        const int darkened = int(unshadowed[pixel * 4U]) - int(shadowed[pixel * 4U]);
        if (darkened > 1 && channel_delta(bare, unshadowed, pixel) <= CHANGE_THRESHOLD) {
            shadow.pixels += darkened > CHANGE_THRESHOLD ? 1U : 0U;
            shadow.darkening += darkened;
        }
    }
    return shadow;
}

}// namespace

// Only a MASK caster takes the cubes' alpha-test pipeline; the rest draw depth only, and the cut-out reaches the plane.
TEST(GoldenRender, MaskCardCastsItsCutoutIntoThePunctualShadowCubes)
{
    SKIP_WITHOUT_GPU();

    const auto opaque_card =
      write_gltf_variant(MASK_CARD_MODEL, "kataglyphis_opaque_punctual_card.gltf", [](nlohmann::json &gltf) {
          gltf["materials"][0].erase("alphaMode");
          gltf["materials"][0].erase("alphaCutoff");
      });
    ASSERT_TRUE(opaque_card.has_value()) << "could not write the OPAQUE twin of " << MASK_CARD_MODEL;

    const std::optional<PunctualCardShadow> masked =
      measure_punctual_card_shadow(sceneConfig::resolveModelPath(MASK_CARD_MODEL));
    if (!masked.has_value()) { GTEST_SKIP() << "frame capture is unsupported here, or the card did not load"; }
    const std::optional<PunctualCardShadow> opaque = measure_punctual_card_shadow(opaque_card->path().string());
    ASSERT_TRUE(opaque.has_value()) << "the OPAQUE twin did not render";

    GTEST_LOG_(INFO) << "punctual card shadow: MASK " << masked->pixels << " px darkened by " << masked->darkening
                     << ", OPAQUE " << opaque->pixels << " px by " << opaque->darkening
                     << "; alpha-tested cube casters " << masked->alphaTested << " and " << opaque->alphaTested;
    // Both lights reach the card, so it takes the alpha-test pipeline once per light; the plane never does.
    EXPECT_EQ(masked->alphaTested, 2U) << "the MASK card did not take the alpha-test pipeline for each light alone";
    EXPECT_EQ(opaque->alphaTested, 0U) << "an OPAQUE caster took the alpha-test pipeline";
    ASSERT_GT(opaque->pixels, 10000U) << "the OPAQUE card's shadow is not in view; the test measures nothing";

    // A solid quad's ratio is 1 (1.10 with the alpha test skipped); the checkerboard's measured 0.56 on llvmpipe.
    const double ratio = masked->darkening / opaque->darkening;
    EXPECT_GT(ratio, 0.05) << "the MASK card casts next to no shadow: its cut-out discards every texel";
    EXPECT_LT(ratio, 0.75) << "the MASK card casts its solid quad: the cube pass skipped its alpha test";
}

// The docks show ground outside the fitted frustum; a point the selected box misses must take a coarser one.
TEST(GoldenRender, ShadowUnderTheEditorDocksTakesACoarserCascade)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    // The docks shrink the scene into its viewport; the scene passes still draw the whole image.
    harness.gui->setOverlayVisible(true);

    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = true;
    scene_vars.cascaded_shadow_intensity = 1.0F;
    scene_vars.directional_light_ambient = 0.0F;
    // Logarithmic splits over 20 units make the near cascades small; the generous default fit holds every point.
    scene_vars.shadow_distance = 20.0F;
    scene_vars.cascade_split_lambda = 1.0F;
    // Under the slab, looking down: the ground the docks cover lies near and to the side, past the near boxes.
    harness.camera->set_camera_position(glm::vec3(0.0F, 3.0F, -4.0F));
    harness.camera->set_orientation(-90.0F, -45.0F);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    const auto &viewport = harness.settings.renderer.scene_viewport;
    GTEST_LOG_(INFO) << "scene viewport (" << viewport.x0 << ", " << viewport.y0 << ") to (" << viewport.x1 << ", "
                     << viewport.y1 << ")";
    ASSERT_GT(viewport.x1 - viewport.x0, 0.0F);
    ASSERT_LT(viewport.x1 - viewport.x0, 0.9F) << "the docks leave the scene the whole width; the test needs them";

    for (const RasterizationMode raster : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const char *name = raster == RasterizationMode::Forward ? "forward" : "deferred";
        SCOPED_TRACE(name);
        harness.settings.renderer.rasterizationMode = raster;
        const RigShadowFrame frame = capture_rig_shadow(harness, SETTLE_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        ASSERT_EQ(frame.radiance.size(), static_cast<size_t>(frame.width) * frame.height * 4U);

        // The boxes the renderer sampled, against two slices of each split: the scene rect's frustum and the image's.
        const Kataglyphis::ViewportFraction rect =
          Kataglyphis::sanitizeViewportFraction(viewport.x0, viewport.y0, viewport.x1, viewport.y1);
        Camera &camera = *harness.camera;
        const uint32_t cascades = static_cast<uint32_t>(std::clamp(scene_vars.num_shadow_cascades, 1, CASCADE_COUNT));
        const std::vector<Kataglyphis::CascadeData> fit = harness.renderer->cascadeFit();
        ASSERT_EQ(fit.size(), cascades);
        const vk::Extent2D output = harness.renderer->outputExtent();
        const float rect_aspect = Kataglyphis::viewportAspectRatio(output.width, output.height, rect);
        // computeCascadeDataInto's bounding sphere; the remap widens the rect's frustum to the image's, as the camera's.
        const auto slice_radius = [&](const glm::mat4 &remap, float near_depth, float far_depth) {
            const glm::mat4 inverse =
              glm::inverse(remap * glm::perspective(glm::radians(camera.get_fov()), rect_aspect, near_depth, far_depth)
                           * camera.calculate_viewmatrix());
            std::array<glm::vec3, 8> corners{};
            glm::vec3 center(0.0F);
            for (size_t corner = 0; corner < corners.size(); ++corner) {
                const glm::vec4 ndc((corner & 4U) != 0U ? 1.0F : -1.0F,
                  (corner & 2U) != 0U ? 1.0F : -1.0F,
                  (corner & 1U) != 0U ? 1.0F : 0.0F,
                  1.0F);
                const glm::vec4 world = inverse * ndc;
                corners[corner] = glm::vec3(world) / world.w;
                center += corners[corner] / static_cast<float>(corners.size());
            }
            float radius = 0.0F;
            for (const glm::vec3 &corner : corners) { radius = std::max(radius, glm::length(corner - center)); }
            return radius;
        };
        // An orthographic box's first row holds 2 / width in its xyz.
        const auto box_width = [](const Kataglyphis::CascadeData &cascade) {
            const glm::mat4 &m = cascade.viewProjMatrix;
            return 2.0F / glm::length(glm::vec3(m[0][0], m[1][0], m[2][0]));
        };
        const float resolution =
          static_cast<float>(Kataglyphis::shadowResolutionForIndex(scene_vars.shadow_map_res_index));
        float split_near =
          std::min(camera.get_near_plane(), std::min(scene_vars.shadow_distance, camera.get_far_plane()) * 0.5F);
        // Where the slice before the current one starts, as cascade_fade measures it: the first from the eye.
        float fade_start = 0.0F;
        for (uint32_t cascade = 0; cascade < cascades; ++cascade) {
            const float rect_radius = slice_radius(glm::mat4(1.0F), split_near, fit[cascade].splitDepth);
            const float image_radius =
              slice_radius(Kataglyphis::makeViewportRemap(rect), split_near, fit[cascade].splitDepth);
            // The next box reaches back over the band it fades in across.
            split_near = fit[cascade].splitDepth
                         - (fit[cascade].splitDepth - fade_start) * static_cast<float>(CASCADE_FADE_PERCENT) / 100.0F;
            fade_start = fit[cascade].splitDepth;
            // The box pads one texel on each side of the sphere's diameter.
            const float rect_width = 2.0F * rect_radius * resolution / (resolution - 2.0F);
            GTEST_LOG_(INFO) << name << ": cascade " << cascade << " box " << box_width(fit[cascade]) << ", the rect's "
                             << rect_width << ", the image's slice " << image_radius / rect_radius
                             << "x the texel size";
            EXPECT_NEAR(box_width(fit[cascade]), rect_width, 1e-3F * rect_width)
              << "cascade " << cascade << " is not fit to the scene rect's frustum";
            EXPECT_GT(image_radius, 1.3F * rect_radius)
              << "the image's frustum costs cascade " << cascade << " no texel density";
        }
        const auto inside = [&](uint32_t cascade, const glm::vec3 &world) {
            const glm::vec4 clip = fit[cascade].viewProjMatrix * glm::vec4(world, 1.0F);
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            return std::abs(ndc.x) <= 1.0F && std::abs(ndc.y) <= 1.0F && ndc.z >= 0.0F && ndc.z <= 1.0F;
        };
        const glm::vec3 eye = camera.get_camera_position();
        const glm::vec3 forward = glm::normalize(camera.get_camera_direction());

        // One pixel inside the rect's edges: a pixel centre on the edge may still lie outside the fitted frustum.
        const auto shown = [&](size_t pixel) {
            const float x = (static_cast<float>(pixel % frame.width) + 0.5F) / static_cast<float>(frame.width);
            const float y = (static_cast<float>(pixel / frame.width) + 0.5F) / static_cast<float>(frame.height);
            const float margin_x = 1.0F / static_cast<float>(frame.width);
            const float margin_y = 1.0F / static_cast<float>(frame.height);
            return x > rect.x0 + margin_x && x < rect.x1 - margin_x && y > rect.y0 + margin_y && y < rect.y1 - margin_y;
        };

        size_t retried = 0;
        size_t sunlit_retried = 0;
        size_t shown_missed = 0;
        size_t shown_core = 0;
        for (size_t pixel = 0; pixel < frame.core.size(); ++pixel) {
            if (!frame.core[pixel]) { continue; }
            if (shown(pixel)) { ++shown_core; }
            const glm::vec3 world = frame.prediction.world[pixel];
            const float depth = glm::dot(world - eye, forward);
            uint32_t selected = 0;
            while (selected + 1U < cascades && depth >= fit[selected].splitDepth) { ++selected; }
            if (inside(selected, world)) { continue; }
            if (shown(pixel)) { ++shown_missed; }
            bool coarser_holds = false;
            for (uint32_t cascade = selected + 1U; cascade < cascades; ++cascade) {
                coarser_holds = coarser_holds || inside(cascade, world);
            }
            if (!coarser_holds) { continue; }
            ++retried;
            if (brightest_channel(frame.radiance, pixel) > SUN_IN_THE_SHADOW) { ++sunlit_retried; }
        }
        GTEST_LOG_(INFO) << name << ": " << sunlit_retried << " of " << retried
                         << " core shadow px whose selected box misses them let the sun through; " << shown_missed
                         << " of the rect's " << shown_core << " core px missed";
        ASSERT_GT(retried, 300U) << "no core shadow pixel lies outside its selected box; the test measures nothing";
        EXPECT_LT(sunlit_retried * 50U, retried) << "a point the selected cascade misses counts as lit";
        // The opaque docks hide every miss, so the image's frustum would only coarsen what the rect shows.
        ASSERT_GT(shown_core, 300U) << "the rect shows no core shadow, so it proves nothing about the fit";
        EXPECT_EQ(shown_missed, 0U) << "the scene rect shows a point its selected cascade misses";
    }
}

namespace {

// Lights a straight shadow edge: a sun of any size sees past a card over x > 0, so the edge crosses the ground along z.
glm::vec3 edge_sun() { return glm::normalize(glm::vec3(0.25F, 1.0F, 0.15F)); }

// A white quad facing up in the plane y = 0, from `x0` to `x1` and 16 deep.
std::optional<GltfVariant> write_flat_quad(const char *file_name, float x0, float x1)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [x0, x1](nlohmann::json &gltf) {
        const nlohmann::json white = {
            { "pbrMetallicRoughness",
              { { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } },
                { "metallicFactor", 0.0 },
                { "roughnessFactor", 1.0 } } },
        };
        // The fixture's card is a unit square that faces +z; a quarter turn lays it down.
        const float half_turn = std::numbers::sqrt2_v<float> / 2.0F;
        const nlohmann::json flat = {
            { "translation", { 0.5F * (x0 + x1), 0.0F, 0.0F } },
            { "rotation", { -half_turn, 0.0F, 0.0F, half_turn } },
            { "scale", { x1 - x0, 16.0F, 1.0F } },
        };
        make_card_scene(gltf, { white }, { { 0U, flat } });
    });
}

struct SunEdgeMode
{
    const char *name;
    RasterizationMode raster;
    bool raytracing;
    bool pathTracing;
    // The deferred path with rays to the sun in place of its shadow maps.
    bool tracedShadows = false;
};

constexpr SunEdgeMode DEFERRED_BY_MAPS{ "deferred", RasterizationMode::Deferred, false, false };
constexpr SunEdgeMode DEFERRED_BY_RAYS{ "deferred with traced shadows",
    RasterizationMode::Deferred,
    false,
    false,
    true };
// Past the frames that a changed scene keeps few samples for, and as many again.
constexpr int TRACED_SHADOW_FRAMES = 64;

std::vector<SunEdgeMode> sun_edge_modes(const EngineHarness &harness)
{
    std::vector<SunEdgeMode> modes = { SunEdgeMode{ "forward", RasterizationMode::Forward, false, false },
        DEFERRED_BY_MAPS };
    // The traced shares need the hardware's structures; the traced modes walk a compute BVH too.
    if (harness.renderer->supportsHardwareRaytracing()) { modes.push_back(DEFERRED_BY_RAYS); }
    if (harness.renderer->tracesRays()) {
        modes.push_back(SunEdgeMode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(SunEdgeMode{ "path traced", RasterizationMode::Forward, false, true });
    }
    return modes;
}

// The card is the startup model, which the settings move, so the ground comes second. The sun alone lights both.
bool lay_ground_under_the_card(EngineHarness &harness, const std::string &ground)
{
    if (!harness.renderer->addModel(ground, glm::mat4(1.0F)).has_value()) { return false; }
    auto &scene_vars = harness.settings.scene;
    const glm::vec3 sun = edge_sun();
    for (int axis = 0; axis < 3; ++axis) { scene_vars.directional_light_direction[axis] = sun[axis]; }
    scene_vars.directional_light_ambient = 0.0F;
    scene_vars.shadows_enabled = true;
    scene_vars.cascaded_shadow_intensity = 1.0F;
    scene_vars.shadow_distance = 15.0F;
    auto &renderer_vars = harness.settings.renderer;
    // One segment: the hit and its sun ray, no bounce that could carry light under the card.
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 1;
    // A quarter of the size still holds 14 pixels across the narrowest penumbra measured.
    renderer_vars.render_scale = 0.25F;
    return true;
}

// Looks down on the middle of the shadow's edge from under the card, which is therefore never in view.
void look_at_the_edge_under(EngineHarness &harness, float height)
{
    constexpr float kPitch = 80.0F;
    const glm::vec3 sun = edge_sun();
    const glm::vec3 edge = glm::vec3(0.0F, height, 0.0F) - sun * (height / sun.y);
    const float away = 0.6F * height;
    harness.camera->set_camera_position(
      edge + away * glm::vec3(0.0F, std::sin(glm::radians(kPitch)), std::cos(glm::radians(kPitch))));
    harness.camera->set_orientation(-90.0F, -kPitch);
}

int frames_until_steady(const SunEdgeMode &mode)
{
    if (mode.tracedShadows) { return TRACED_SHADOW_FRAMES; }
    return mode.pathTracing ? path_traced_history(4, 2) : SETTLE_FRAMES;
}

void draw_sun_in(EngineHarness &harness, const SunEdgeMode &mode, float size)
{
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.rasterizationMode = mode.raster;
    renderer_vars.raytracing = mode.raytracing;
    renderer_vars.pathTracing = mode.pathTracing;
    renderer_vars.traced_shadows = mode.tracedShadows;
    harness.settings.scene.directional_light_angular_size = size;
}

void move_card_to(EngineHarness &harness, float height)
{
    harness.settings.scene.model_position[1] = height;
    harness.settings.scene.model_transform_changed = true;
    harness.render_frame();
    harness.settings.scene.model_transform_changed = false;
}

struct SunShares
{
    std::vector<float> seen;
    uint32_t width = 0;
    uint32_t height = 0;
};

// The share of the sun's light each ground pixel keeps under a card `height` up, against the card out of its way.
SunShares sun_shares(EngineHarness &harness, const SunEdgeMode &mode, float height, float size)
{
    draw_sun_in(harness, mode, size);
    SunShares shares;
    const auto radiance_with_the_card_at = [&](float y) {
        move_card_to(harness, y);
        harness.render_frames(frames_until_steady(mode));
        return harness.capture_hdr_frame(shares.width, shares.height);
    };
    // Under the ground the card shades nothing in view.
    const std::vector<float> open = radiance_with_the_card_at(-5.0F);
    const std::vector<float> under = radiance_with_the_card_at(height);
    for (std::size_t pixel = 0; pixel < std::min(open.size(), under.size()) / 4U; ++pixel) {
        const float light = open[pixel * 4U + 1U];
        shares.seen.push_back(light > 0.0F ? under[pixel * 4U + 1U] / light : std::numeric_limits<float>::quiet_NaN());
    }
    return shares;
}

// The share of a sun `size` degrees across that the ground at `point` sees past a card over x > 0 at `height`.
float sun_in_view(const glm::vec3 &point, float height, float size)
{
    const glm::vec3 sun = edge_sun();
    const glm::vec3 t = glm::normalize(glm::cross(sun, glm::vec3(0.0F, 0.0F, 1.0F)));
    const glm::vec3 b = glm::cross(sun, t);
    // A ray meets the card where this is positive, so the edge cuts the sun's disk along a straight line.
    const auto past = [&](const glm::vec3 &ray) { return point.x * ray.y + height * ray.x; };
    const float across = std::tan(glm::radians(0.5F * size)) * glm::length(glm::vec2(past(t), past(b)));
    const float x = std::clamp(-past(sun) / across, -1.0F, 1.0F);
    return 0.5F + (x * std::sqrt(1.0F - x * x) + std::asin(x)) / std::numbers::pi_v<float>;
}

// The share of a sun `size` degrees across that each pixel's ground sees past the card.
std::vector<float> suns_in_view(EngineHarness &harness, uint32_t width, uint32_t height, float card, float size)
{
    const glm::mat4 to_world = harness_inverse_view_projection(harness, width, height);
    const glm::vec3 eye = harness.camera->get_camera_position();
    std::vector<float> shares;
    shares.reserve(static_cast<std::size_t>(width) * height);
    for (std::size_t pixel = 0; pixel < shares.capacity(); ++pixel) {
        const glm::vec2 at((static_cast<float>(pixel % width) + 0.5F) / static_cast<float>(width),
          (static_cast<float>(pixel / width) + 0.5F) / static_cast<float>(height));
        const glm::vec4 far_point = to_world * glm::vec4(at * 2.0F - 1.0F, FAR_DEPTH, 1.0F);
        const glm::vec3 direction = glm::vec3(far_point) / far_point.w - eye;
        shares.push_back(sun_in_view(eye - direction * (eye.y / direction.y), card, size));
    }
    return shares;
}

// How far measured shares stray from the expected: over the penumbra's pixels, and the mean of its worst tenth.
struct EdgeStrays
{
    std::size_t pixels = 0;
    double rms = 0.0;
    double worst_tenth = 0.0;
};

EdgeStrays compare_with_the_disk(EngineHarness &harness, const SunShares &shares, float height, float size)
{
    const std::vector<float> in_view = suns_in_view(harness, shares.width, shares.height, height, size);
    EdgeStrays strays;
    double squares = 0.0;
    std::array<double, 10> sums{};
    std::array<std::size_t, 10> counts{};
    for (std::size_t pixel = 0; pixel < shares.seen.size(); ++pixel) {
        const float expected = in_view[pixel];
        if (expected <= 0.001F || expected >= 0.999F) { continue; }
        const double off = static_cast<double>(shares.seen[pixel]) - static_cast<double>(expected);
        const auto tenth = static_cast<std::size_t>(expected * 10.0F);
        sums[tenth] += off;
        ++counts[tenth];
        squares += off * off;
        ++strays.pixels;
    }
    strays.rms = std::sqrt(squares / static_cast<double>(std::max<std::size_t>(strays.pixels, 1U)));
    for (std::size_t tenth = 0; tenth < counts.size(); ++tenth) {
        const double mean = std::abs(sums[tenth]) / static_cast<double>(std::max<std::size_t>(counts[tenth], 1U));
        strays.worst_tenth = std::max(strays.worst_tenth, mean);
    }
    return strays;
}

}// namespace

// A straight edge cuts the sun's disk along a line, so the share of it a point still sees has a closed form.
TEST(GoldenRender, AShadowsEdgeSpreadsOverTheSunsDiskInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const auto card = write_flat_quad("kataglyphis_edge_card.gltf", 0.0F, 10.0F);
    const auto ground = write_flat_quad("kataglyphis_edge_ground.gltf", -12.0F, 12.0F);
    ASSERT_TRUE(card.has_value() && ground.has_value()) << "could not write the card and its ground";
    const std::string card_path = card->string();
    const ScopedModelOverride model_override(card_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_TRUE(lay_ground_under_the_card(harness, ground->string())) << "the ground did not load";

    struct Case
    {
        float height;
        std::array<float, 3> sizes;
    };
    for (const Case &edge : { Case{ 4.0F, { 2.0F, 5.0F, 10.0F } }, Case{ 1.5F, { 3.0F, 5.0F, 10.0F } } }) {
        look_at_the_edge_under(harness, edge.height);
        for (const SunEdgeMode &mode : sun_edge_modes(harness)) {
            for (const float size : edge.sizes) {
                std::ostringstream name;
                name << mode.name << ", a card " << edge.height << " up, a sun of " << size << " degrees";
                SCOPED_TRACE(name.str());
                const SunShares shares = sun_shares(harness, mode, edge.height, size);
                ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
                ASSERT_EQ(shares.seen.size(), static_cast<std::size_t>(shares.width) * shares.height);
                const EdgeStrays strays = compare_with_the_disk(harness, shares, edge.height, size);
                GTEST_LOG_(INFO) << name.str() << ": " << strays.pixels << " penumbra px stray " << strays.rms
                                 << " (rms), " << strays.worst_tenth << " (a tenth's mean, at worst)";
                ASSERT_GT(strays.pixels, 1000U) << "the penumbra is not in view; the test measures nothing";
                EXPECT_LT(strays.rms, 0.08) << "the edge does not follow the sun's disk";
                EXPECT_LT(strays.worst_tenth, 0.05) << "a part of the edge is too light or too dark";
            }
        }
    }
}

// A sun without a size leaves edges as sharp as the pixels; without soft edges the maps, not the rays, draw any sun so.
TEST(GoldenRender, ASunWithoutASizeCastsAHardEdgeInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const auto card = write_flat_quad("kataglyphis_edge_card.gltf", 0.0F, 10.0F);
    const auto ground = write_flat_quad("kataglyphis_edge_ground.gltf", -12.0F, 12.0F);
    ASSERT_TRUE(card.has_value() && ground.has_value()) << "could not write the card and its ground";
    const std::string card_path = card->string();
    const ScopedModelOverride model_override(card_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_TRUE(lay_ground_under_the_card(harness, ground->string())) << "the ground did not load";
    harness.settings.scene.pcf_radius = 0;

    constexpr float kHeight = 4.0F;
    look_at_the_edge_under(harness, kHeight);
    for (const SunEdgeMode &mode : sun_edge_modes(harness)) {
        SCOPED_TRACE(mode.name);
        // The pixels that hold a part of the sun, for every row of the frame.
        const auto partly_lit_per_row = [&](float size, bool soft_edges) {
            harness.settings.scene.soft_shadow_edges = soft_edges;
            const SunShares shares = sun_shares(harness, mode, kHeight, size);
            const auto partly =
              std::ranges::count_if(shares.seen, [](float share) { return share > 0.05F && share < 0.95F; });
            return static_cast<double>(partly) / static_cast<double>(std::max(shares.height, 1U));
        };
        const double hard = partly_lit_per_row(0.0F, true);
        const double soft = partly_lit_per_row(5.0F, true);
        const bool mapped = !mode.raytracing && !mode.pathTracing && !mode.tracedShadows;
        // Traced shadows go on with other rays than the capture before drew, so the same edge is a little another.
        EXPECT_NEAR(partly_lit_per_row(5.0F, false), mapped ? hard : soft, mode.tracedShadows ? 0.1 * soft : 0.0)
          << "soft edges steer the shadow maps' filter alone";
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        GTEST_LOG_(INFO) << mode.name << ": " << hard << " partly lit px a row under a hard sun, " << soft
                         << " under one of 5 degrees";
        // The edge crosses every row once, and a pixel's jitter or a texel's border spans two at most.
        EXPECT_LE(hard, 2.0) << "a sun without a size casts a soft edge";
        EXPECT_GT(soft, 10.0) << "the edge is hard whatever the sun's size, or not in view";
    }
}

namespace {

double rms_apart(const std::vector<float> &a, const std::vector<float> &b)
{
    double squares = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        const double off = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        if (!std::isfinite(off)) { continue; }
        squares += off * off;
        ++count;
    }
    return std::sqrt(squares / static_cast<double>(std::max<std::size_t>(count, 1U)));
}

// The card over its ground, seen from under its edge; false when a file could not be written or loaded.
bool stand_under_the_edge(EngineHarness &harness, float height)
{
    const auto ground = write_flat_quad("kataglyphis_edge_ground.gltf", -12.0F, 12.0F);
    if (!ground.has_value() || !lay_ground_under_the_card(harness, ground->string())) { return false; }
    look_at_the_edge_under(harness, height);
    return true;
}

}// namespace

// Rays and maps find the same casters: only the edge, whose width the sun's size sets, may tell them apart.
TEST(GoldenRender, TracedShadowsAreTheMapsAwayFromTheEdge)
{
    SKIP_WITHOUT_GPU();

    const auto card = write_flat_quad("kataglyphis_edge_card.gltf", 0.0F, 10.0F);
    ASSERT_TRUE(card.has_value()) << "could not write the card";
    const std::string card_path = card->string();
    const ScopedModelOverride model_override(card_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    constexpr float kHeight = 4.0F;
    constexpr float kSize = 5.0F;
    ASSERT_TRUE(stand_under_the_edge(harness, kHeight)) << "the ground did not load";

    const SunShares mapped = sun_shares(harness, DEFERRED_BY_MAPS, kHeight, kSize);
    const SunShares traced = sun_shares(harness, DEFERRED_BY_RAYS, kHeight, kSize);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_EQ(traced.seen.size(), mapped.seen.size());
    // Of a sun half as large again nothing or everything is in view, so neither way draws an edge there.
    const std::vector<float> in_view = suns_in_view(harness, traced.width, traced.height, kHeight, 1.5F * kSize);
    std::size_t umbra = 0;
    std::size_t open = 0;
    double sum = 0.0;
    double worst = 0.0;
    for (std::size_t pixel = 0; pixel < in_view.size(); ++pixel) {
        const bool dark = in_view[pixel] <= 0.0F;
        if (!dark && in_view[pixel] < 1.0F) { continue; }
        ++(dark ? umbra : open);
        const double off = std::abs(static_cast<double>(traced.seen[pixel]) - static_cast<double>(mapped.seen[pixel]));
        sum += off;
        worst = std::max(worst, off);
    }
    const double mean = sum / static_cast<double>(std::max<std::size_t>(umbra + open, 1U));
    GTEST_LOG_(INFO) << umbra << " px in the umbra and " << open << " in the open differ by " << mean << " (mean), "
                     << worst << " (at worst)";
    ASSERT_GT(std::min(umbra, open), 1000U) << "the edge leaves too little on one side";
    // The running mean still holds up to 0.005 of the light from before the card moved in.
    EXPECT_LT(mean, 0.004);
    EXPECT_LT(worst, 0.01);
}

// A still view goes on with its samples: it nears the sun's disk and stops changing.
TEST(GoldenRender, AStillViewsTracedShadowSettles)
{
    SKIP_WITHOUT_GPU();

    const auto card = write_flat_quad("kataglyphis_edge_card.gltf", 0.0F, 10.0F);
    ASSERT_TRUE(card.has_value()) << "could not write the card";
    const std::string card_path = card->string();
    const ScopedModelOverride model_override(card_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    constexpr float kHeight = 4.0F;
    constexpr float kSize = 10.0F;
    ASSERT_TRUE(stand_under_the_edge(harness, kHeight)) << "the ground did not load";

    // Without the card the ground's light is the same in each pixel's every frame.
    SunShares shares;
    draw_sun_in(harness, DEFERRED_BY_RAYS, kSize);
    move_card_to(harness, -5.0F);
    harness.render_frames(TRACED_SHADOW_FRAMES);
    const std::vector<float> open = harness.capture_hdr_frame(shares.width, shares.height);
    const auto shares_now = [&] {
        const std::vector<float> lit = harness.capture_hdr_frame(shares.width, shares.height);
        std::vector<float> seen;
        for (std::size_t i = 1; i < std::min(lit.size(), open.size()); i += 4U) { seen.push_back(lit[i] / open[i]); }
        return seen;
    };
    // Off for a while, so the history starts with the card in its place.
    draw_sun_in(harness, DEFERRED_BY_MAPS, kSize);
    move_card_to(harness, kHeight);
    harness.render_frames(SETTLE_FRAMES);
    draw_sun_in(harness, DEFERRED_BY_RAYS, kSize);
    const auto strays = [&](std::vector<float> seen) {
        shares.seen = std::move(seen);
        return compare_with_the_disk(harness, shares, kHeight, kSize);
    };
    std::vector<float> before = shares_now();
    std::vector<float> after = shares_now();
    const double restless = rms_apart(before, after);
    const EdgeStrays young = strays(std::move(after));
    harness.render_frames(200);
    before = shares_now();
    after = shares_now();
    const double still = rms_apart(before, after);
    const EdgeStrays grown = strays(std::move(after));
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    GTEST_LOG_(INFO) << "two frames in " << young.rms << " (rms) off the disk, moving by " << restless
                     << " a frame; after 200 more " << grown.rms << ", moving by " << still;
    ASSERT_GT(grown.pixels, 1000U) << "the penumbra is not in view; the test measures nothing";
    EXPECT_LT(grown.rms, 0.03) << "a still view does not converge on the sun's disk";
    EXPECT_LT(grown.rms, 0.5 * young.rms);
    EXPECT_LT(still, 0.002) << "a still view flickers";
}

// A caster that left takes its shadow along: the samples of before the move leave the mean within its settling frames.
TEST(GoldenRender, AMovedCastersTracedShadowLeavesItsPlace)
{
    SKIP_WITHOUT_GPU();

    const auto card = write_flat_quad("kataglyphis_edge_card.gltf", 0.0F, 10.0F);
    ASSERT_TRUE(card.has_value()) << "could not write the card";
    const std::string card_path = card->string();
    const ScopedModelOverride model_override(card_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    constexpr float kHeight = 4.0F;
    ASSERT_TRUE(stand_under_the_edge(harness, kHeight)) << "the ground did not load";

    draw_sun_in(harness, DEFERRED_BY_RAYS, 5.0F);
    uint32_t width = 0;
    uint32_t height = 0;
    move_card_to(harness, -5.0F);
    harness.render_frames(TRACED_SHADOW_FRAMES);
    const std::vector<float> open = harness.capture_hdr_frame(width, height);
    move_card_to(harness, kHeight);
    // As many samples as a pixel ever keeps, which a shadow that only averaged would hold on to.
    harness.render_frames(300);
    const std::vector<float> under = harness.capture_hdr_frame(width, height);
    move_card_to(harness, -5.0F);
    harness.render_frames(40);
    const std::vector<float> left = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_EQ(left.size(), open.size());
    std::size_t shadowed = 0;
    double darkest = 1.0;
    for (std::size_t i = 1; i < open.size(); i += 4U) {
        if (under[i] > 0.1F * open[i]) { continue; }
        ++shadowed;
        darkest = std::min(darkest, static_cast<double>(left[i]) / static_cast<double>(open[i]));
    }
    GTEST_LOG_(INFO) << shadowed << " px were in the umbra; 40 frames after it left the darkest has " << darkest
                     << " of its light";
    ASSERT_GT(shadowed, 1000U) << "the umbra is not in view; the test measures nothing";
    EXPECT_GT(darkest, 0.97) << "the old shadow stays";
}

// F12's shot has a history of its own: it draws until the shadow is steady, and the screen's goes on after it.
TEST(GoldenRender, AScreenshotsTracedShadowIsSteadyAndKeepsTheScreensSamples)
{
    SKIP_WITHOUT_GPU();

    const auto card = write_flat_quad("kataglyphis_edge_card.gltf", 0.0F, 10.0F);
    ASSERT_TRUE(card.has_value()) << "could not write the card";
    const std::string card_path = card->string();
    const ScopedModelOverride model_override(card_path.c_str());
    const Kataglyphis::TestSupport::ScopedTempDir dir("f12-traced-shadow");
    ASSERT_FALSE(dir.path().empty());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    harness.renderer->setScreenshotDirectory(dir.path());
    constexpr float kHeight = 4.0F;
    ASSERT_TRUE(stand_under_the_edge(harness, kHeight)) << "the ground did not load";
    move_card_to(harness, kHeight);
    harness.render_frames(SETTLE_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    draw_sun_in(harness, DEFERRED_BY_RAYS, 10.0F);
    const std::vector<uint8_t> young = harness.capture_frame(width, height);
    harness.render_frames(200);
    const std::vector<uint8_t> grown = harness.capture_frame(width, height);
    harness.settings.renderer.screenshot_requested = true;
    harness.render_frame();
    harness.renderer->waitForScreenshots();
    const std::vector<uint8_t> after = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    const SavedPicture shot = read_png(dir.path() / "screenshot-000.png");
    ASSERT_FALSE(shot.rgba.empty()) << "the shot saved no PNG";

    // Outlines fall on other pixels in the larger shot, so only the soft parts of the grown picture are compared.
    std::vector<std::size_t> soft;
    for (uint32_t y = 2; y + 2 < height; ++y) {
        for (uint32_t x = 2; x + 2 < width; ++x) {
            int lowest = 255;
            int highest = 0;
            for (uint32_t near = 0; near < 25; ++near) {
                const std::size_t at = static_cast<std::size_t>(y + near / 5U - 2U) * width + x + near % 5U - 2U;
                lowest = std::min<int>(lowest, grown[at * 4U + 1U]);
                highest = std::max<int>(highest, grown[at * 4U + 1U]);
            }
            if (highest - lowest <= 12) { soft.push_back(static_cast<std::size_t>(y) * width + x); }
        }
    }
    ASSERT_GT(soft.size(), grown.size() / 8U) << "outlines fill the view";
    // Green alone, which a shot's channel order cannot swap; a larger picture's nearest pixel, whose noise stays whole.
    const auto levels_apart = [&](const std::vector<uint8_t> &picture, uint32_t across, uint32_t down) {
        // Both show the same height of the scene, but a wider shot shows more beside it.
        const double wider = static_cast<double>(across) * height / (static_cast<double>(down) * width);
        double squares = 0.0;
        for (const std::size_t pixel : soft) {
            const double aside = ((static_cast<double>(pixel % width) + 0.5) / width - 0.5) / wider;
            const auto x = static_cast<std::size_t>((aside + 0.5) * across);
            const std::size_t y = (2U * (pixel / width) + 1U) * down / (2U * height);
            const double off =
              static_cast<double>(picture[(y * across + x) * 4U + 1U]) - static_cast<double>(grown[pixel * 4U + 1U]);
            squares += off * off;
        }
        return std::sqrt(squares / static_cast<double>(soft.size()));
    };
    const double of_young = levels_apart(young, width, height);
    const double of_shot = levels_apart(shot.rgba, shot.width, shot.height);
    const double of_after = levels_apart(after, width, height);
    GTEST_LOG_(INFO) << "off the grown picture: a first frame " << of_young << " levels (rms), the shot " << of_shot
                     << ", the frame after it " << of_after;
    EXPECT_LT(of_shot, 0.5 * of_young) << "the shot shows a first frame's noise";
    EXPECT_LT(of_after, 0.1 * of_young) << "the shot threw the screen's samples away";
}
