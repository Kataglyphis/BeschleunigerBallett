// Goldens: four samples on the forward path, its edges, its insides, and the clouds behind its silhouettes.

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

// The radiance displayed_byte turns into `level`, by bisection, as the curve only rises.
double radiance_of(int level)
{
    float low = 0.0F;
    float high = 64.0F;
    for (int step = 0; step < 40; ++step) {
        const float middle = 0.5F * (low + high);
        (displayed_byte(middle) < level ? low : high) = middle;
    }
    return static_cast<double>(high);
}

// Pixels with none of `edge` within two pixels, inside a two-pixel border.
std::vector<bool> away_from(const std::vector<bool> &edge, uint32_t width, uint32_t height)
{
    std::vector<bool> inside(edge.size());
    for (size_t pixel = 0; pixel < edge.size(); ++pixel) { inside[pixel] = !edge[pixel]; }
    return eroded(eroded(inside, width, height), width, height);
}

}// namespace

// An opaque, a masked and a glass card's staircases become quarter steps, and flat regions keep their pixels.
TEST(GoldenRender, MsaaSoftensTheForwardStaircaseInQuarterStepsAndLeavesFlatRegionsAlone)
{
    SKIP_WITHOUT_GPU();

    nlohmann::json masked = unlit_material(glm::dvec4(1.0));
    masked["alphaMode"] = "MASK";
    // Each turned 20 degrees about the view axis, so every edge is a staircase of one-pixel steps without samples.
    const auto turned_card = [](float x) {
        const float turn = glm::radians(20.0F);
        return card_node(glm::vec3(x, 0.0F, 0.0F),
          glm::vec3(std::cos(turn), std::sin(turn), 0.0F),
          glm::vec3(-std::sin(turn), std::cos(turn), 0.0F));
    };
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_msaa_cards.gltf", [&](auto &gltf) {
        make_card_scene(gltf,
          { unlit_material(glm::dvec4(1.0)), masked, unlit_material(glm::dvec4(1.0, 1.0, 1.0, 0.5)) },
          { { 0, turned_card(-1.4F) }, { 1, turned_card(0.0F) }, { 2, turned_card(1.4F) } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the slanted cards";

    ScopedModelOverride cards(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // The disabled sky holds no red, so a pixel's red is the share of its samples a white card covers.
    scene_vars.skybox_enabled = false;
    constexpr float kDistance = 3.6F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, kDistance));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    struct Frame
    {
        std::vector<uint8_t> display;
        std::vector<float> hdr;
    };
    const auto capture = [&](MsaaMode mode) {
        renderer_vars.msaaMode = mode;
        harness.render_frames(SETTLE_FRAMES);
        Frame frame;
        frame.display = harness.capture_frame(width, height);
        frame.hdr = harness.capture_hdr_frame(width, height);
        return frame;
    };
    ASSERT_EQ(renderer_vars.msaaMode, MsaaMode::Off) << "one sample is the default";
    const Frame off = capture(MsaaMode::Off);
    const Frame four = capture(MsaaMode::Four);
    const Frame off_again = capture(MsaaMode::Off);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    const size_t pixels = static_cast<size_t>(width) * height;
    ASSERT_EQ(off.display.size(), pixels * 4U);
    ASSERT_EQ(off.hdr.size(), pixels * 4U);
    ASSERT_EQ(four.display.size(), off.display.size());
    ASSERT_EQ(four.hdr.size(), off.hdr.size());
    EXPECT_EQ(off_again.display, off.display) << "switching the samples on and off moved the one-sample frame";

    struct Card
    {
        const char *name;
        float x;
    };
    std::vector<bool> edge(pixels, false);
    for (const Card &card : { Card{ "opaque", -1.4F }, Card{ "masked", 0.0F }, Card{ "glass", 1.4F } }) {
        SCOPED_TRACE(card.name);
        const uint32_t from = std::max(card_column(card.x - 0.7F, kDistance, width, height), 1U);
        const uint32_t to = std::min(card_column(card.x + 0.7F, kDistance, width, height), width - 1U);
        const size_t centre = static_cast<size_t>(height / 2U) * width + card_column(card.x, kDistance, width, height);
        const auto full = static_cast<double>(off.hdr[centre * 4U]);
        ASSERT_GT(full, 0.1) << "no card at the middle of its columns - check the placement";
        const auto share = [full](const Frame &frame, size_t pixel) {
            return static_cast<double>(frame.hdr[pixel * 4U]) / full;
        };
        const auto partial = [](double covered) { return covered > 0.1 && covered < 0.9; };
        size_t edges = 0;
        size_t off_partial = 0;
        size_t four_partial = 0;
        double worst_step = 0.0;
        for (uint32_t y = 1; y + 1U < height; ++y) {
            for (uint32_t x = from; x < to; ++x) {
                const size_t pixel = static_cast<size_t>(y) * width + x;
                const double quarters = share(four, pixel) * 4.0;
                worst_step = std::max(worst_step, std::abs(quarters - std::round(quarters)));
                const double here = share(off, pixel);
                const bool steps = std::abs(here - share(off, pixel - 1U)) > 0.1
                                   || std::abs(here - share(off, pixel + 1U)) > 0.1
                                   || std::abs(here - share(off, pixel - width)) > 0.1
                                   || std::abs(here - share(off, pixel + width)) > 0.1;
                if (!steps) { continue; }
                edge[pixel] = true;
                ++edges;
                if (partial(here)) { ++off_partial; }
                if (partial(share(four, pixel))) { ++four_partial; }
            }
        }
        GTEST_LOG_(INFO) << card.name << ": radiance " << full << "; of " << edges << " edge px " << off_partial
                         << " partly covered at one sample, " << four_partial << " at four; farthest from a quarter "
                         << worst_step / 4.0;
        ASSERT_GT(edges, 500U) << "the card shows too little edge - check the placement";
        // The control: at one sample a pixel is the card or the sky.
        EXPECT_EQ(off_partial, 0U) << "the one-sample frame already blends its edges, so the measure sees no MSAA";
        EXPECT_GT(static_cast<double>(four_partial), 0.3 * static_cast<double>(edges))
          << "four samples did not soften the staircase";
        // The resolve is the samples' plain mean of the linear radiance, so a pixel holds 0 to 4 quarters of the card.
        EXPECT_LT(worst_step, 0.05) << "a pixel is no mean of four samples";
    }

    const std::vector<bool> flat = away_from(edge, width, height);
    size_t flat_pixels = 0;
    size_t flat_moved = 0;
    for (size_t pixel = 0; pixel < pixels; ++pixel) {
        if (!flat[pixel]) { continue; }
        ++flat_pixels;
        if (channel_delta(off.display, four.display, pixel) > 0) { ++flat_moved; }
    }
    ASSERT_GT(flat_pixels, pixels / 2U);
    EXPECT_EQ(flat_moved, 0U) << "four samples moved pixels away from every edge";
}

// SSAO's prepass keeps one sample a pixel while forward takes four: its occlusion and a surface's shading stay.
TEST(GoldenRender, MsaaKeepsTheOcclusionAndTheShadingInsideASurface)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    auto &renderer_vars = harness.useForwardRaster();
    // The sky's light alone, all of which SSAO may take.
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 1.0F;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture = [&](MsaaMode mode, float ssao) {
        renderer_vars.msaaMode = mode;
        renderer_vars.ssao_strength = ssao;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    const std::vector<uint8_t> one_open = capture(MsaaMode::Off, 0.0F);
    const std::vector<uint8_t> one_occluded = capture(MsaaMode::Off, 1.0F);
    const std::vector<uint8_t> four_occluded = capture(MsaaMode::Four, 1.0F);
    // The resolved depth, SSAO's prepass of its own, the samples' colour and depth, and the spread.
    EXPECT_EQ(harness.renderer->sceneTargetFootprint().forward.images, 5U) << "SSAO lost its one-sample prepass";
    const std::vector<uint8_t> four_open = capture(MsaaMode::Four, 0.0F);
    EXPECT_EQ(harness.renderer->sceneTargetFootprint().forward.images, 4U) << "the prepass outlived SSAO";
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    const size_t pixels = static_cast<size_t>(width) * height;
    ASSERT_EQ(one_open.size(), pixels * 4U);
    ASSERT_EQ(four_occluded.size(), one_open.size());

    // Any step of the one-sample frames is an edge here: a silhouette, or a triangle's within a surface.
    std::vector<bool> edge(pixels, false);
    for (uint32_t y = 1; y + 1U < height; ++y) {
        for (uint32_t x = 1; x + 1U < width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * width + x;
            const double here = luminance_of(one_open, pixel);
            for (const size_t neighbour : { pixel - 1U, pixel + 1U, pixel - width, pixel + width }) {
                if (std::abs(here - luminance_of(one_open, neighbour)) > 4.0) { edge[pixel] = true; }
            }
        }
    }
    const std::vector<bool> flat = away_from(edge, width, height);
    size_t inside = 0;
    size_t inside_moved = 0;
    double one_removed = 0.0;
    double four_removed = 0.0;
    for (size_t pixel = 0; pixel < pixels; ++pixel) {
        one_removed += luminance_of(one_open, pixel) - luminance_of(one_occluded, pixel);
        four_removed += luminance_of(four_open, pixel) - luminance_of(four_occluded, pixel);
        if (!flat[pixel]) { continue; }
        ++inside;
        if (channel_delta(one_occluded, four_occluded, pixel) > 1) { ++inside_moved; }
    }
    GTEST_LOG_(INFO) << inside_moved << " of " << inside << " px inside a surface moved; SSAO took "
                     << one_removed / static_cast<double>(pixels) << " levels a pixel at one sample, "
                     << four_removed / static_cast<double>(pixels) << " at four";
    ASSERT_GT(inside, pixels / 4U) << "too few pixels away from an edge to judge";
    EXPECT_LT(static_cast<double>(inside_moved), 0.002 * static_cast<double>(inside))
      << "four samples shade the inside of a surface otherwise than one";
    ASSERT_GT(one_removed, 0.0) << "SSAO darkened nothing";
    EXPECT_NEAR(four_removed, one_removed, 0.05 * one_removed) << "four samples take another occlusion than one";
    EXPECT_EQ(validation.errorCount(), 0) << "a frame logged an error";
}

// The pixels a wall's sides half cover show the cloud behind it, through the depth resolve's spread.
TEST(GoldenRender, MsaaSilhouettesInFrontOfACloudAreClouded)
{
    SKIP_WITHOUT_GPU();

    constexpr float kDistance = 20.0F;
    // Both sides cut their pixel in the middle, two samples to the left of the cut and two to the right.
    const float pixels_per_unit =
      0.5F * static_cast<float>(WINDOW_HEIGHT) / std::tan(glm::radians(45.0F) * 0.5F) / kDistance;
    const float half_width = (std::floor(3.0F * pixels_per_unit) + 0.5F) / pixels_per_unit;
    constexpr float kHalfHeight = 2.0F;
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_msaa_wall.gltf", [&](auto &gltf) {
        make_card_scene(gltf,
          { unlit_material(glm::dvec4(0.0, 0.0, 0.0, 1.0)) },
          { { 0,
            card_node(glm::vec3(0.0F),
              glm::vec3(2.0F * half_width, 0.0F, 0.0F),
              glm::vec3(0.0F, 2.0F * kHalfHeight, 0.0F)) } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the wall";

    ScopedModelOverride wall(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    // Neither the black wall nor the disabled sky holds red, so all of a pixel's red is the cloud's.
    scene_vars.skybox_enabled = false;
    scene_vars.shadows_enabled = false;
    scene_vars.clouds_enabled = true;
    scene_vars.cloud_shadows = false;
    // Fog that fills the box under a strong sun: its radiance is far above a level's rounding.
    scene_vars.cloud_coverage_threshold = 0.0F;
    scene_vars.cloud_powder_effect = false;
    scene_vars.directional_light_radiance = 10.0F;
    // As in Rust, only the full-resolution march reads the spread.
    scene_vars.cloud_half_resolution = false;
    place_cloud_box(scene_vars, glm::vec3(0.0F, 0.0F, -10.0F), glm::vec3(8.0F, 5.0F, 3.0F), 1.0F);
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, kDistance));
    harness.camera->set_orientation(-90.0F, 0.0F);
    renderer_vars.msaaMode = MsaaMode::Four;
    harness.render_frames(WARMUP_FRAMES);

    // With SSAO the prepass's depth exists too, which has one sample and no spread: the clouds must not take it.
    for (const float ssao : { 0.0F, 0.7F }) {
        SCOPED_TRACE(ssao > 0.0F ? "with SSAO's prepass" : "without SSAO");
        renderer_vars.ssao_strength = ssao;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_EQ(width, static_cast<uint32_t>(WINDOW_WIDTH)) << "the wall's sides are placed for this window";
        ASSERT_EQ(height, static_cast<uint32_t>(WINDOW_HEIGHT)) << "the wall's sides are placed for this window";
        ASSERT_EQ(frame.size(), static_cast<size_t>(width) * height * 4U);
        dump_cloud_frame(ssao > 0.0F ? "msaa-ssao" : "msaa", frame, width, height);
        const auto red = [&](uint32_t x, uint32_t y) {
            return static_cast<int>(frame[(static_cast<size_t>(y) * width + x) * 4U]);
        };

        const uint32_t left = card_column(-half_width, kDistance, width, height);
        const uint32_t right = card_column(half_width, kDistance, width, height);
        const uint32_t half_rows = static_cast<uint32_t>(kHalfHeight * pixels_per_unit) - 3U;
        double edge_sum = 0.0;
        double sky_sum = 0.0;
        int brightest = 0;
        size_t bare = 0;
        size_t clouded_wall = 0;
        size_t count = 0;
        for (uint32_t y = height / 2U - half_rows; y < height / 2U + half_rows; ++y) {
            for (const auto &[side, outwards] : { std::pair{ left, -2 }, std::pair{ right, 2 } }) {
                const auto beside = static_cast<uint32_t>(static_cast<int>(side) + outwards);
                const auto within = static_cast<uint32_t>(static_cast<int>(side) - outwards);
                edge_sum += radiance_of(red(side, y));
                sky_sum += radiance_of(red(beside, y));
                brightest = std::max(brightest, red(beside, y));
                if (red(side, y) == 0) { ++bare; }
                if (red(within, y) > 1) { ++clouded_wall; }
                ++count;
            }
        }
        const double edge_mean = edge_sum / static_cast<double>(count);
        const double sky_mean = sky_sum / static_cast<double>(count);
        GTEST_LOG_(INFO) << "cloud radiance on the silhouette " << edge_mean << ", beside it " << sky_mean << " (up to "
                         << brightest << " levels), " << bare << " of " << count << " silhouette px bare";
        ASSERT_GT(sky_mean, 0.05) << "too little cloud beside the wall to judge";
        ASSERT_LT(brightest, 250) << "the cloud beside the wall is white, which hides its radiance";
        EXPECT_EQ(clouded_wall, 0U) << "the cloud behind the wall drew over it";
        EXPECT_EQ(bare, 0U) << "silhouette pixels got no cloud: the march stopped at the nearest sample";
        // Two of the four samples see past the wall.
        EXPECT_NEAR(edge_mean / sky_mean, 0.5, 0.1) << "the silhouette does not show its share of the cloud";
    }
}
