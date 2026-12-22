// Goldens: the clouds dim the sun where their box blocks it, in every mode, and an empty box casts nothing.

#include "ScopedDispatchFault.hpp"
#include "common/LightDirection.hpp"
#include <algorithm>

// Last: it imports the engine.
#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::Test::GoldenMetrics::compare_shadow_masks;
using Kataglyphis::Test::GoldenMetrics::ShadowAgreement;
using Kataglyphis::TestSupport::DispatchFault;
using Kataglyphis::TestSupport::FaultedBuffers;
using Kataglyphis::TestSupport::ScopedDispatchFault;

namespace {

// A dense box in front of the rig's slab, above the camera's eye line (y 6), whose shadow falls on the open ground.
constexpr glm::vec3 kCloudCentre{ 0.0F, 8.0F, 12.0F };
constexpr glm::vec3 kCloudHalf{ 2.5F, 1.5F, 2.5F };
// Coverage 0 fills the box; at this density a few units of it let almost no sun through.
constexpr float kCloudDensity = 8.0F;
// The noise leaves kCloudDensity's core about 0.14 of the sun; eight times it leaves none a pixel can show.
constexpr float kOpaqueCloudDensity = 64.0F;
const WorldBox kCloudBox{ kCloudCentre - kCloudHalf, kCloudCentre + kCloudHalf };
// Past the bilinear map's texels and the box outline's soft chord either side of the analytic edge.
constexpr uint32_t kCoreBandPx = 6U;

// The settings hold the way towards the Sun; the predictions take the way its light travels.
glm::vec3 sun_travel(const GUISceneSharedVars &vars)
{
    return Kataglyphis::sunTravelDirection(glm::vec3(
      vars.directional_light_direction[0], vars.directional_light_direction[1], vars.directional_light_direction[2]));
}

void place_shadowing_box(GUISceneSharedVars &vars)
{
    vars.clouds_enabled = true;
    vars.cloud_shadows = true;
    vars.cloud_coverage_threshold = 0.0F;
    place_cloud_box(vars, kCloudCentre, kCloudHalf, kCloudDensity);
}

// The sun alone lights the rig: no cascades, no sky, and a full-strength mix, so a shadow holds T of the sun.
void sun_only(EngineHarness &harness)
{
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    scene_vars.cascaded_shadow_intensity = 1.0F;
    scene_vars.directional_light_ambient = 0.0F;
    scene_vars.skybox_enabled = false;
    // One segment: the hit and its sun ray, no bounce that could carry light into the shadow.
    harness.settings.renderer.pathTracingSamplesPerPixel = 1;
    harness.settings.renderer.pathTracingMaxBounces = 1;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
}

struct RenderMode
{
    const char *name;
    RasterizationMode raster;
    bool raytracing;
    bool pathTracing;
};

// Every mode this device can draw.
std::vector<RenderMode> render_modes(const EngineHarness &harness)
{
    std::vector<RenderMode> modes = { RenderMode{ "forward", RasterizationMode::Forward, false, false },
        RenderMode{ "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->supportsHardwareRaytracing()) {
        modes.push_back(RenderMode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(RenderMode{ "path traced", RasterizationMode::Forward, false, true });
    }
    return modes;
}

double luminance_at(const std::vector<float> &radiance, size_t pixel)
{
    return 0.2126 * static_cast<double>(radiance[pixel * 4U]) + 0.7152 * static_cast<double>(radiance[pixel * 4U + 1U])
           + 0.0722 * static_cast<double>(radiance[pixel * 4U + 2U]);
}

double mean_luminance(const std::vector<float> &radiance, const std::vector<bool> &mask)
{
    double sum = 0.0;
    size_t count = 0;
    for (size_t pixel = 0; pixel < mask.size(); ++pixel) {
        if (!mask[pixel]) { continue; }
        sum += luminance_at(radiance, pixel);
        ++count;
    }
    return count > 0U ? sum / static_cast<double>(count) : 0.0;
}

size_t count_of(const std::vector<bool> &mask)
{ return static_cast<size_t>(std::count(mask.begin(), mask.end(), true)); }

// Ground pixels well inside the box's shadow and well outside it, neither shadowed nor hidden by the slab.
struct CloudShadowRegions
{
    std::vector<GroundPixel> cloud;
    std::vector<bool> core;
    std::vector<bool> lit;
    std::vector<bool> slab_core;
};

CloudShadowRegions cloud_shadow_regions(EngineHarness &harness, uint32_t width, uint32_t height)
{
    const glm::mat4 inverse = harness_inverse_view_projection(harness, width, height);
    const glm::vec3 travel = sun_travel(harness.settings.scene);
    const GroundShadowPrediction cloud =
      predict_ground_shadow(inverse, width, height, SHADOW_RIG_GROUND, kCloudBox, travel);
    const GroundShadowPrediction slab =
      predict_ground_shadow(inverse, width, height, SHADOW_RIG_GROUND, SHADOW_RIG_SLAB, travel);
    const size_t pixels = static_cast<size_t>(width) * height;
    std::vector<GroundPixel> cloud_only(pixels, GroundPixel::NotGround);
    std::vector<GroundPixel> open(pixels, GroundPixel::NotGround);
    std::vector<GroundPixel> slab_only(pixels, GroundPixel::NotGround);
    for (size_t pixel = 0; pixel < pixels; ++pixel) {
        const bool slab_lit = slab.pixels[pixel] == GroundPixel::Lit;
        const bool cloud_lit = cloud.pixels[pixel] == GroundPixel::Lit;
        if (slab_lit && cloud.pixels[pixel] == GroundPixel::Shadowed) { cloud_only[pixel] = GroundPixel::Shadowed; }
        if (slab_lit && cloud_lit) { open[pixel] = GroundPixel::Shadowed; }
        if (cloud_lit && slab.pixels[pixel] == GroundPixel::Shadowed) { slab_only[pixel] = GroundPixel::Shadowed; }
    }
    return CloudShadowRegions{ .cloud = cloud.pixels,
        .core = shadow_core(cloud_only, width, height, kCoreBandPx),
        .lit = shadow_core(open, width, height, kCoreBandPx),
        .slab_core = shadow_core(slab_only, width, height, kCoreBandPx) };
}

// Whether the last recorded frame baked the cloud shadow map.
bool recorded_cloud_shadow(const EngineHarness &harness)
{
    const std::vector<std::string> &stages = harness.renderer->renderStageRegistry().lastRecorded();
    return std::find(stages.begin(), stages.end(), "cloud_shadow") != stages.end();
}

}// namespace

// The shadow lies where the box stands between the ground and the sun, and follows the sun when it turns.
TEST(GoldenRender, CloudShadowFallsWhereTheBoxBlocksTheSun)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    sun_only(harness);
    place_shadowing_box(scene_vars);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    struct SunCase
    {
        const char *name;
        glm::vec3 towards_sun;
    };
    const std::array<SunCase, 2> cases{ { { "default sun", glm::vec3(0.5F, 0.8F, 0.3F) },
      { "sun from the other side", glm::vec3(-0.5F, 0.8F, 0.3F) } } };
    std::vector<ShadowAgreement> results;
    for (const SunCase &sun_case : cases) {
        SCOPED_TRACE(sun_case.name);
        for (int axis = 0; axis < 3; ++axis) {
            scene_vars.directional_light_direction[axis] = sun_case.towards_sun[axis];
        }
        uint32_t width = 0;
        uint32_t height = 0;
        scene_vars.cloud_shadows = true;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<float> shadowed = harness.capture_hdr_frame(width, height);
        scene_vars.cloud_shadows = false;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<float> bare = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_EQ(shadowed.size(), static_cast<size_t>(width) * height * 4U);
        ASSERT_EQ(bare.size(), shadowed.size());

        const CloudShadowRegions regions = cloud_shadow_regions(harness, width, height);
        std::vector<bool> measured(regions.cloud.size(), false);
        for (size_t pixel = 0; pixel < measured.size(); ++pixel) {
            measured[pixel] = luminance_at(shadowed, pixel) < 0.5 * luminance_at(bare, pixel);
        }
        const ShadowAgreement agreement = compare_shadow_masks(regions.cloud, measured, width, height, kCoreBandPx);
        results.push_back(agreement);
        GTEST_LOG_(INFO) << sun_case.name << ": compared " << agreement.compared << " px, agreement "
                         << agreement.agreement() << ", shadowed predicted " << agreement.predicted_shadowed
                         << " measured " << agreement.measured_shadowed << ", centroid predicted ("
                         << agreement.predicted_centroid.x << ", " << agreement.predicted_centroid.y << ") measured ("
                         << agreement.measured_centroid.x << ", " << agreement.measured_centroid.y << ")";

        ASSERT_GT(agreement.predicted_shadowed, 2000U) << "Too little predicted cloud shadow in view; move the box.";
        EXPECT_GT(agreement.agreement(), 0.97) << "The cloud shadow is not where the box and the sun put it.";
        EXPECT_LT(glm::distance(agreement.predicted_centroid, agreement.measured_centroid), 8.0)
          << "The cloud shadow's centroid is off the predicted one.";
    }

    // A stale map would keep the first sun's shadow: the turned sun must move it the way the geometry does.
    const glm::dvec2 predicted_shift = results[1].predicted_centroid - results[0].predicted_centroid;
    const glm::dvec2 measured_shift = results[1].measured_centroid - results[0].measured_centroid;
    EXPECT_GT(glm::length(predicted_shift), 20.0) << "The two suns barely move the predicted shadow.";
    EXPECT_GT(glm::dot(predicted_shift, measured_shift), 0.9 * glm::dot(predicted_shift, predicted_shift))
      << "The cloud shadow moved (" << measured_shift.x << ", " << measured_shift.y << ") px, the geometry says ("
      << predicted_shift.x << ", " << predicted_shift.y << ").";
}

// Every mode dims the sun by the one map; a box the coverage empties and hidden clouds change no pixel.
TEST(GoldenRender, CloudShadowsDarkenEveryModeAndAnEmptyBoxCastsNone)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    sun_only(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    for (const RenderMode &mode : render_modes(harness)) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        const int frames = mode.pathTracing ? path_traced_history(4, 2) : SETTLE_FRAMES;
        uint32_t width = 0;
        uint32_t height = 0;
        const auto capture = [&] {
            harness.render_frames(frames);
            return harness.capture_hdr_frame(width, height);
        };

        place_shadowing_box(scene_vars);
        const std::vector<float> shadowed = capture();
        scene_vars.cloud_shadows = false;
        const std::vector<float> bare = capture();
        scene_vars.cloud_shadows = true;
        scene_vars.cloud_coverage_threshold = 1.0F;
        const std::vector<float> empty = capture();
        scene_vars.clouds_enabled = false;
        const std::vector<float> hidden = capture();
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        for (const std::vector<float> *frame : { &shadowed, &bare, &empty, &hidden }) {
            ASSERT_EQ(frame->size(), static_cast<size_t>(width) * height * 4U);
        }

        const CloudShadowRegions regions = cloud_shadow_regions(harness, width, height);
        ASSERT_GT(count_of(regions.core), 2000U) << "Too little cloud shadow in view; the test measures nothing.";
        ASSERT_GT(count_of(regions.lit), 20000U) << "Too little open ground in view.";
        const double ratio = mean_luminance(shadowed, regions.core) / mean_luminance(bare, regions.core);
        const double lit_ratio = mean_luminance(shadowed, regions.lit) / mean_luminance(bare, regions.lit);
        GTEST_LOG_(INFO) << mode.name << ": the shadow core keeps " << ratio << " of its sun, the open ground "
                         << lit_ratio;

        // The path tracer's one sample per pixel and frame leaves noise in a short history.
        EXPECT_LT(ratio, mode.pathTracing ? 0.35 : 0.2) << "the dense box barely dims the sun";
        if (mode.pathTracing) {
            EXPECT_NEAR(lit_ratio, 1.0, 0.05) << "the box dimmed ground it does not shade";
            EXPECT_NEAR(mean_luminance(empty, regions.core) / mean_luminance(bare, regions.core), 1.0, 0.05)
              << "a box the coverage empties cast a shadow";
            EXPECT_NEAR(mean_luminance(hidden, regions.core) / mean_luminance(bare, regions.core), 1.0, 0.05)
              << "hidden clouds cast a shadow";
            continue;
        }
        size_t moved = 0;
        for (size_t pixel = 0; pixel < regions.lit.size(); ++pixel) {
            if (!regions.lit[pixel]) { continue; }
            for (size_t c = 0; c < 3U; ++c) {
                if (shadowed[pixel * 4U + c] != bare[pixel * 4U + c]) {
                    ++moved;
                    break;
                }
            }
        }
        EXPECT_EQ(moved, 0U) << "the box changed ground outside its shadow: off the map its transmittance must be 1";
        EXPECT_TRUE(empty == bare) << "a box the coverage empties cast a shadow";
        EXPECT_TRUE(hidden == bare) << "hidden clouds cast a shadow";
    }
}

// The sky's light dims under the box too, by one share in every mode; a box the coverage empties takes none of it.
TEST(GoldenRender, CloudsDimTheSkysLightUnderThemInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    sun_only(harness);
    // The sky alone, and a sun straight up, so the box's shadow regions lie right under it.
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 1.0F;
    scene_vars.directional_light_direction[0] = 0.0F;
    scene_vars.directional_light_direction[1] = 1.0F;
    scene_vars.directional_light_direction[2] = 0.0F;
    place_shadowing_box(scene_vars);
    scene_vars.cloud_density_multiplier = kOpaqueCloudDensity;
    // The hit and one bounce, which is what brings the path tracer the sky.
    renderer_vars.pathTracingMaxBounces = 2;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    for (const RenderMode &mode : render_modes(harness)) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        const int frames = mode.pathTracing ? path_traced_history(8, 4) : SETTLE_FRAMES;
        uint32_t width = 0;
        uint32_t height = 0;
        const auto capture = [&](bool shadows, float coverage) {
            scene_vars.cloud_shadows = shadows;
            scene_vars.cloud_coverage_threshold = coverage;
            harness.render_frames(frames);
            return harness.capture_hdr_frame(width, height);
        };
        const std::vector<float> dimmed = capture(true, 0.0F);
        const CloudShadowRegions regions = cloud_shadow_regions(harness, width, height);
        const std::vector<float> bare = capture(false, 0.0F);
        const std::vector<float> empty = capture(true, 1.0F);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_EQ(dimmed.size(), static_cast<size_t>(width) * height * 4U);
        ASSERT_GT(count_of(regions.core), 2000U) << "Too little ground under the box in view.";

        const double kept = mean_luminance(dimmed, regions.core) / mean_luminance(bare, regions.core);
        GTEST_LOG_(INFO) << mode.name << ": the ground under the box keeps " << kept << " of the sky's light";
        // The box covers about a tenth of that ground's sky, by the same form factor the raster modes take.
        EXPECT_NEAR(kept, 0.9, 0.05) << "the box dims the sky's light by another share than it covers";
        if (mode.pathTracing) {
            EXPECT_NEAR(mean_luminance(empty, regions.core) / mean_luminance(bare, regions.core), 1.0, 0.02);
        } else {
            EXPECT_TRUE(empty == bare) << "a box the coverage empties dimmed the sky's light";
        }
    }
}

// At the default strength and ambient, an opaque cloud's shadow is as dark as the slab's cascade shadow.
TEST(GoldenRender, AnOpaqueCloudShadowMatchesACascadeShadow)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    const GUISceneSharedVars defaults{};
    scene_vars.shadows_enabled = true;
    scene_vars.cascaded_shadow_intensity = defaults.cascaded_shadow_intensity;
    scene_vars.directional_light_ambient = defaults.directional_light_ambient;
    // The skybox's IBL lights both cores alike, but the navy's analytic ambient keeps the frame repeatable.
    scene_vars.skybox_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    place_shadowing_box(scene_vars);
    scene_vars.cloud_density_multiplier = kOpaqueCloudDensity;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    for (const RasterizationMode path : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const char *name = path == RasterizationMode::Forward ? "forward" : "deferred";
        SCOPED_TRACE(name);
        renderer_vars.rasterizationMode = path;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> hdr = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_EQ(hdr.size(), static_cast<size_t>(width) * height * 4U);

        const CloudShadowRegions regions = cloud_shadow_regions(harness, width, height);
        ASSERT_GT(count_of(regions.core), 2000U) << "Too little cloud shadow in view.";
        ASSERT_GT(count_of(regions.slab_core), 2000U) << "Too little of the slab's shadow in view.";
        const double cloud = mean_luminance(hdr, regions.core);
        const double slab = mean_luminance(hdr, regions.slab_core);
        const double open = mean_luminance(hdr, regions.lit);
        GTEST_LOG_(INFO) << name << ": cloud shadow " << cloud << ", cascade shadow " << slab << ", open ground "
                         << open;

        EXPECT_NEAR(cloud / slab, 1.0, 0.1) << "the strength mix treats an opaque cloud unlike a cascade shadow";
        EXPECT_LT(cloud, 0.8 * open) << "the cloud shadow is not a shadow at the default strength";
    }
}

// A frame dropped after it recorded the bake never ran it, so the map still holds the old sun's shadow.
TEST(GoldenRender, CloudShadowRebakesAfterAFrameThatRecordedItWasDropped)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    place_shadowing_box(scene_vars);
    // Still clouds: only the sun's turn below may rebake.
    for (float &axis : scene_vars.cloud_wind) { axis = 0.0F; }
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    harness.render_frame();
    ASSERT_FALSE(recorded_cloud_shadow(harness)) << "precondition: still clouds under a still sun keep their bake";

    scene_vars.directional_light_direction[0] = -scene_vars.directional_light_direction[0];
    {
        const ScopedDispatchFault fault(
          DispatchFault::End, 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, FaultedBuffers::ResetInScope);
        harness.render_frame();
        EXPECT_GE(fault.calls(), 1) << "the frame never ended its command buffer";
    }
    ASSERT_TRUE(recorded_cloud_shadow(harness)) << "precondition: the dropped frame recorded the turned sun's bake";
    ASSERT_FALSE(harness.renderer->hasFatalFrameError()) << "a dropped frame ended the run";

    harness.render_frame();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_TRUE(recorded_cloud_shadow(harness))
      << "the dropped frame's bake counted, so the map keeps the old sun's shadow until the next change";
    harness.render_frame();
    EXPECT_FALSE(recorded_cloud_shadow(harness)) << "the submitted bake did not count";
}

// The owner's rule: the path tracer averages the shadow the wind drifts and restarts when the clouds change.
TEST(GoldenRender, CloudShadowWindKeepsThePathTracedMeanAndADensityChangeRestartsIt)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }

    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracing = true;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    auto &scene_vars = harness.settings.scene;
    place_shadowing_box(scene_vars);
    ASSERT_NE(scene_vars.cloud_wind[0], 0.0F) << "precondition: the default clouds drift";
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    const std::uint64_t before = harness.feedback.pathTracingAccumulatedSamples;
    ASSERT_GE(before, 1U) << "the path tracer drew nothing";

    for (int frame = 1; frame <= SETTLE_FRAMES; ++frame) {
        harness.settings.time_seconds += 0.1;
        harness.render_frame();
        EXPECT_TRUE(recorded_cloud_shadow(harness)) << "the wind moved the noise but the map kept its bake";
        EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, before + static_cast<std::uint64_t>(frame))
          << "the drifting cloud shadow restarted the path-traced mean";
    }

    scene_vars.cloud_density_multiplier *= 0.5F;
    harness.render_frame();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, 1U) << "a density change kept the path-traced mean";
}
