// Goldens: emission, texture slots and UVs, alpha masks and blending, and normal maps draw right in every mode.

#include "ScopedDispatchFault.hpp"
#include "ScopedLogCapture.hpp"
#include "ScopedTempDir.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.upload_route;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::TestSupport::CapturedRecord;
using Kataglyphis::TestSupport::ScopedLogCapture;
using Kataglyphis::TestSupport::ScopedTempDir;

namespace {

// Image 0 is valid base64 but not a decodable image; image 1 is a valid PNG.
constexpr const char *CORRUPT_EMBEDDED_IMAGE_MODEL = "Models/GltfTest/corrupt_embedded_image.gltf";
// A card with a normal texture and nothing else, the base for a normal-map control.
constexpr const char *NORMAL_MAP_CARD_MODEL = "Models/GltfTest/uv_transform_normal_only_card.gltf";
// One texel (218, 128, 218): a tangent-space normal tilted 45 degrees toward +T, as a glTF data URI.
constexpr const char *TILTED_NORMAL_PNG =
  "data:image/png;base64,"
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR42mO41XALAARsAjUuHifuAAAAAElFTkSuQmCC";
// TILTED_NORMAL_PNG's texel with blue 0, as a two-channel (BC5) map decodes: z must be rebuilt from x and y.
constexpr const char *TILTED_TWO_CHANNEL_NORMAL_PNG =
  "data:image/png;base64,"
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR42mO41cAAAAOSAVvHBuFyAAAAAElFTkSuQmCC";
// One texel (128, 38, 218): a tangent-space normal tilted 45 degrees toward -B, as a glTF data URI.
constexpr const char *TILTED_AGAINST_BITANGENT_PNG =
  "data:image/png;base64,"
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR42mNoULsFAAKqAYGCutYQAAAAAElFTkSuQmCC";

}// namespace

// The build-integrity check only sees material.emission as text; this proves it actually brightens pixels.
TEST(GoldenRender, EmissiveMaterialBrightensTheFrame)
{
    SKIP_WITHOUT_GPU();

    {
        // Probe here: the skip macro's `return` only leaves the TEST from this depth, not from the lambda.
        ScopedModelOverride rig(SHADOW_RIG_MODEL);
        EngineHarness probe;
        SKIP_WITHOUT_FRAME_CAPTURE(probe);
    }

    const glm::mat4 placement = panel_free_card_placement();
    const auto dark_twin = write_gltf_variant(EMISSIVE_CARD_MODEL,
      "kataglyphis_emissive_card_dark.gltf",
      [](nlohmann::json &gltf) { gltf["materials"][0]["emissiveFactor"] = { 0.0, 0.0, 0.0 }; });
    ASSERT_TRUE(dark_twin.has_value()) << "could not write the non-emissive twin of " << EMISSIVE_CARD_MODEL;
    const std::string dark_twin_path = dark_twin->string();

    // One harness per card: addModel only adds, so a swap would measure both cards.
    const auto capture_card_mean = [&placement](const char *card_model, const char *label) {
        ScopedModelOverride rig(SHADOW_RIG_MODEL);
        EngineHarness harness;

        harness.useForwardRaster();
        harness.settings.scene.shadows_enabled = true;
        harness.render_frames(WARMUP_FRAMES);
        if (harness.renderer->hasDeviceLost()) {
            ADD_FAILURE() << "Device lost while warming up (" << label << ").";
            return std::optional<double>();
        }

        const auto added = harness.renderer->addModel(card_model, placement);
        if (!added.has_value()) {
            ADD_FAILURE() << "adding the " << label << " card failed";
            return std::optional<double>();
        }
        harness.render_frames(SETTLE_FRAMES);
        if (harness.renderer->hasDeviceLost()) {
            ADD_FAILURE() << "Device lost after adding the " << label << " card.";
            return std::optional<double>();
        }

        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        if (frame.empty()) {
            ADD_FAILURE() << label << " card capture returned no pixels.";
            return std::optional<double>();
        }
        return std::optional<double>(mean_luminance_in_crop(frame, width, height, panel_free_card_box(width, height)));
    };

    const std::optional<double> emissive_mean = capture_card_mean(EMISSIVE_CARD_MODEL, "emissive");
    ASSERT_TRUE(emissive_mean.has_value());
    const std::optional<double> dark_mean = capture_card_mean(dark_twin_path.c_str(), "non-emissive twin");
    ASSERT_TRUE(dark_mean.has_value());

    GTEST_LOG_(INFO) << "card-region mean luminance: emissive " << *emissive_mean << ", non-emissive twin "
                     << *dark_mean;

    // The twin differs in emission alone; the metallic card, the control until 2026-11-21, brightened with N1's gain.
    constexpr double MARGIN = 10.0;
    EXPECT_GT(*emissive_mean, *dark_mean + MARGIN)
      << "The emissive card's own region is not meaningfully brighter than the non-emissive control; "
         "material.emission is likely not reaching this shading path.";
}

// An 8-bit UNORM G-buffer clips emission to 1.0; the debug scene, since the rig's sky diverges on its own.
TEST(GoldenRender, EmissiveStrengthSurvivesTheDeferredGBuffer)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = false;
    harness.settings.scene.shadows_enabled = true;

    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    const auto added = harness.renderer->addModel(EMISSIVE_STRENGTH_CARD_MODEL, panel_free_card_placement());
    ASSERT_TRUE(added.has_value()) << "adding the emissive-strength card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> forward = harness.capture_frame(width, height);
    ASSERT_FALSE(forward.empty()) << "Forward capture returned no pixels.";

    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> deferred = harness.capture_frame(width, height);
    ASSERT_FALSE(deferred.empty()) << "Deferred capture returned no pixels.";

    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_EQ(forward.size(), deferred.size());

    double abs_diff_sum = 0.0;
    for (size_t i = 0; i < forward.size(); ++i) {
        abs_diff_sum += std::abs(static_cast<int>(forward[i]) - static_cast<int>(deferred[i]));
    }
    const double mean_abs_diff = abs_diff_sum / static_cast<double>(forward.size());
    GTEST_LOG_(INFO) << "emissive-strength deferred-vs-forward mean abs channel diff: " << mean_abs_diff;

    if (const auto dump = antfrastructure::environment::variable("KATAGLYPHIS_EMISSIVE_DUMP")) {
        const std::string base = *dump;
        const auto stride = static_cast<int>(width) * 4;
        stbi_write_png((base + "-forward.png").c_str(), int(width), int(height), 4, forward.data(), stride);
        stbi_write_png((base + "-deferred.png").c_str(), int(width), int(height), 4, deferred.data(), stride);
    }

    // Measured: sits between the shipped float format and an eR8G8B8A8Unorm revert.
    constexpr double MEAN_ABS_DIFF_LIMIT = 0.7;
    EXPECT_LT(mean_abs_diff, MEAN_ABS_DIFF_LIMIT)
      << "Deferred diverges from forward on the emissive-strength card; the G-buffer attachment is likely "
         "clipping a strength>1 emitter again.";
}

// Sponza is the release default scene, so all its textures must fit even a device with only MAX_TEXTURE_COUNT slots.
TEST(GoldenRender, SponzaBindsEveryTextureSlot)
{
    SKIP_WITHOUT_GPU();

    const std::string sponza = sceneConfig::resolveModelPath("Models/crytek-sponza/sponza_triag.obj");
    if (!std::filesystem::exists(sponza)) { GTEST_SKIP() << "Sponza model not present"; }

    ScopedModelOverride sponza_override(sponza.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);

    EXPECT_LE(harness.scene->getTextureCount(0), static_cast<uint32_t>(MAX_TEXTURE_COUNT))
      << "Sponza needs more texture slots than MAX_TEXTURE_COUNT provides.";

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while binding Sponza's textures.";
    ASSERT_FALSE(frame.empty()) << "Frame capture returned no pixels.";
}

namespace {

// More cards, each with a texture of its own, than MAX_TEXTURE_COUNT, in rows that fill the picture.
constexpr int TEXTURED_CARDS = 200;
constexpr int CARDS_IN_A_ROW = 20;

// One of the seven colours that read the same in a linear factor and an sRGB texel; a neighbour's is another.
glm::ivec3 card_color(int card)
{
    const int bits = card % 7 + 1;
    return { bits & 1, (bits >> 1) & 1, (bits >> 2) & 1 };
}

std::string one_texel_png(const glm::ivec3 &color)
{
    const std::array<uint8_t, 4> texel{ static_cast<uint8_t>(color.r * 255),
        static_cast<uint8_t>(color.g * 255),
        static_cast<uint8_t>(color.b * 255),
        255 };
    std::vector<std::byte> png;
    stbi_write_png_to_func(
      [](void *out, void *data, int size) {
          const auto *bytes = static_cast<const std::byte *>(data);
          static_cast<std::vector<std::byte> *>(out)->insert(
            static_cast<std::vector<std::byte> *>(out)->end(), bytes, bytes + size);
      },
      &png,
      1,
      1,
      4,
      texel.data(),
      4);
    return "data:image/png;base64," + base64(png);
}

std::optional<GltfVariant> write_many_cards(const char *file_name, bool textured)
{
    std::vector<nlohmann::json> materials;
    std::vector<std::pair<size_t, nlohmann::json>> nodes;
    for (int card = 0; card < TEXTURED_CARDS; ++card) {
        const glm::ivec3 color = card_color(card);
        nlohmann::json material = unlit_material(textured ? glm::dvec4(1.0) : glm::dvec4(glm::dvec3(color), 1.0));
        if (textured) { material["pbrMetallicRoughness"]["baseColorTexture"]["index"] = card; }
        materials.push_back(material);
        const auto column = static_cast<float>(card % CARDS_IN_A_ROW);
        const auto row = static_cast<float>(card / CARDS_IN_A_ROW);
        nodes.emplace_back(
          static_cast<size_t>(card), upright_card(glm::vec3(0.1F * column - 0.95F, 0.1F * row - 0.45F, 0.0F), 0.08F));
    }
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&](nlohmann::json &gltf) {
        make_card_scene(gltf, materials, nodes);
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        if (!textured) { return; }
        gltf["images"] = nlohmann::json::array();
        gltf["textures"] = nlohmann::json::array();
        for (int card = 0; card < TEXTURED_CARDS; ++card) {
            gltf["images"].push_back({ { "uri", one_texel_png(card_color(card)) } });
            gltf["textures"].push_back({ { "source", card } });
        }
    });
}

struct ManyCardsRun
{
    std::vector<std::vector<uint8_t>> frames;
    uint32_t textures = 0;
    uint32_t slots = 0;
    size_t warnings = 0;
    bool skipped = true;
};

// The cards forward, deferred and path traced.
ManyCardsRun render_many_cards(const std::string &model)
{
    const ScopedModelOverride scene(model.c_str());
    const ScopedLogCapture log;
    ScopedValidationErrorCounter validation_errors;
    EngineHarness harness;
    ManyCardsRun run;
    if (!Kataglyphis::TestSupport::frameCaptureAvailable(harness)) { return run; }
    run.skipped = false;
    run.slots = harness.renderer->sharedDevice()->textureSlots().count;
    harness.settings.scene.skybox_enabled = false;
    harness.camera->set_near_plane(0.1F);
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 1.5F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    const auto capture = [&] {
        uint32_t width = 0;
        uint32_t height = 0;
        harness.render_frames(WARMUP_FRAMES);
        run.frames.push_back(harness.capture_frame(width, height));
    };
    harness.useForwardRaster();
    capture();
    harness.settings.renderer.rasterizationMode = RasterizationMode::Deferred;
    capture();
    harness.settings.renderer.pathTracing = true;
    capture();
    run.textures = harness.scene->getTextureCount(0);
    const std::vector<CapturedRecord> records = log.records();
    run.warnings = static_cast<size_t>(std::count_if(records.begin(), records.end(), [](const CapturedRecord &record) {
        return record.text.contains("Texture slots exhausted");
    }));
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0);
    return run;
}

// Pixels that differ clearly, of a picture's.
size_t unlike_pixels(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    size_t unlike = 0;
    for (size_t pixel = 0; pixel < a.size() / 4U; ++pixel) { unlike += channel_delta(a, b, pixel) > 64 ? 1U : 0U; }
    return unlike;
}

}// namespace

// Each card shows its texture's colour, so the scene looks as one whose materials carry the colours themselves.
TEST(GoldenRender, AModelWithMoreTexturesThanTheFixedCountDrawsEachOfThem)
{
    SKIP_WITHOUT_GPU();

    const auto textured = write_many_cards("kataglyphis_many_textures.gltf", true);
    const auto plain = write_many_cards("kataglyphis_many_colours.gltf", false);
    ASSERT_TRUE(textured.has_value() && plain.has_value()) << "could not write the cards";
    const ManyCardsRun expected = render_many_cards(plain->string());
    if (expected.skipped) { GTEST_SKIP() << "frame capture is unsupported here"; }
    if (expected.slots < static_cast<uint32_t>(TEXTURED_CARDS)) {
        GTEST_SKIP() << "this device has only " << expected.slots << " texture slots";
    }
    const ManyCardsRun drawn = render_many_cards(textured->string());
    ASSERT_EQ(drawn.textures, static_cast<uint32_t>(TEXTURED_CARDS)) << "the loader merged textures";
    EXPECT_EQ(drawn.warnings, 0U);

    // A device with the fixed count says what it cannot show, and stays inside the array.
    const ScopedEnvVar few_slots("KATAGLYPHIS_TEXTURE_SLOTS", "128");
    const ManyCardsRun cut_short = render_many_cards(textured->string());
    EXPECT_EQ(cut_short.slots, static_cast<uint32_t>(MAX_TEXTURE_COUNT));
    EXPECT_EQ(cut_short.warnings, 1U);

    constexpr std::array<const char *, 3> PATHS{ "forward", "deferred", "path traced" };
    for (size_t path = 0; path < PATHS.size(); ++path) {
        SCOPED_TRACE(PATHS.at(path));
        const std::vector<uint8_t> &picture = expected.frames.at(path);
        ASSERT_FALSE(picture.empty());
        ASSERT_EQ(drawn.frames.at(path).size(), picture.size());
        ASSERT_EQ(cut_short.frames.at(path).size(), picture.size());
        // 0.1 % leaves room for edges the path tracer samples.
        const size_t pixels = picture.size() / 4U;
        EXPECT_LT(unlike_pixels(drawn.frames.at(path), picture), pixels / 1000U);
        EXPECT_GT(unlike_pixels(cut_short.frames.at(path), picture), pixels / 50U)
          << "the cards past slot 128 are not in the picture, so this test shows nothing";
    }
}

// OxidANT drops a corrupt image's slot and renumbers the later textureIDs, so none indexes past the descriptor array.
TEST(GoldenRender, CorruptEmbeddedImageKeepsTextureSlotsAligned)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride corrupt_override(CORRUPT_EMBEDDED_IMAGE_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost())
      << "Device lost loading a model with a corrupt embedded image - the failed decode was not handled.";

    EXPECT_EQ(harness.scene->getTextureCount(0), 1U) << "the corrupt image has no slot, the valid one its own";
}

// A 50/50 checkerboard changes about half its bounding box when discard works; KATAGLYPHIS_MASK_DUMP dumps PNGs.
TEST(GoldenRender, MaskCardDiscardsCutoutTexelsVisually)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // A: the base scene, before the card is added.
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    // Upper right, clear of the ImGui panel and the card's floor shadow.
    const glm::mat4 placement = card_placement("MASK_X", 2.5F);
    const auto added = harness.renderer->addModel(MASK_CARD_MODEL, placement);
    ASSERT_TRUE(added.has_value()) << "adding the mask card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    // B: with the card.
    uint32_t w2 = 0;
    uint32_t h2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(w2, h2);
    ASSERT_FALSE(after.empty());
    ASSERT_EQ(width, w2);
    ASSERT_EQ(height, h2);

    const auto changed_at = [&](uint32_t x, uint32_t y) {
        const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
        return std::abs(static_cast<int>(before[b]) - static_cast<int>(after[b])) > 12
               || std::abs(static_cast<int>(before[b + 1U]) - static_cast<int>(after[b + 1U])) > 12
               || std::abs(static_cast<int>(before[b + 2U]) - static_cast<int>(after[b + 2U])) > 12;
    };

    // The FPS text and the floor shadow would otherwise pollute the bounding box.
    const uint32_t scan_x0 = (width * 68U) / 100U;
    const uint32_t scan_y1 = (height * 62U) / 100U;

    uint32_t minx = width;
    uint32_t miny = height;
    uint32_t maxx = 0;
    uint32_t maxy = 0;
    size_t changed_total = 0;
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            if (changed_at(x, y)) {
                ++changed_total;
                minx = std::min(minx, x);
                maxx = std::max(maxx, x);
                miny = std::min(miny, y);
                maxy = std::max(maxy, y);
            }
        }
    }

    if (const auto dump = antfrastructure::environment::variable("KATAGLYPHIS_MASK_DUMP")) {
        const std::string base = *dump;
        std::vector<uint8_t> diff(before.size(), 0U);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
                const bool in_scan = (x >= scan_x0 && y < scan_y1);
                const uint8_t v = changed_at(x, y) ? 255U : 0U;
                diff[b] = v;
                diff[b + 1U] = in_scan ? v : static_cast<uint8_t>(v / 3U);// dim outside the scan box
                diff[b + 2U] = in_scan ? v : static_cast<uint8_t>(v / 3U);
                diff[b + 3U] = 255U;
            }
        }
        const auto stride = static_cast<int>(width) * 4;
        stbi_write_png((base + "-before.png").c_str(), int(width), int(height), 4, before.data(), stride);
        stbi_write_png((base + "-after.png").c_str(), int(width), int(height), 4, after.data(), stride);
        stbi_write_png((base + "-diff.png").c_str(), int(width), int(height), 4, diff.data(), stride);
    }

    ASSERT_GT(changed_total, 200U)
      << "the card barely changed the upper-right region - not visible there (framing/culling)";

    const double box_area = static_cast<double>(maxx - minx + 1U) * static_cast<double>(maxy - miny + 1U);
    const double changed_fraction = static_cast<double>(changed_total) / box_area;
    GTEST_LOG_(INFO) << "mask card: changed " << changed_total << " px in upper-right, bbox [" << minx << "," << miny
                     << ".." << maxx << "," << maxy << "] fraction-in-box " << changed_fraction;

    // Measured between discard on and off; grey cut-out texels keep "off" below 1.0.
    EXPECT_LT(changed_fraction, 0.55)
      << "the card footprint changed too fully - cut-out texels are NOT being discarded";
    EXPECT_GT(changed_fraction, 0.20) << "the changed pixels are too sparse to be the checkerboard - check framing";
}

// Any of FORCE_OPAQUE on either ray or an eOpaque BLAS skips any-hit, so all three must stay relaxed.
TEST(GoldenRender, MaskCardDiscardsCutoutTexelsInRaytracing)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }

    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.raytracing = true;
    renderer_vars.pathTracing = false;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // A: the base scene, before the card is added.
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    const glm::mat4 placement = card_placement("MASK_X", 2.5F);
    const auto added = harness.renderer->addModel(MASK_CARD_MODEL, placement);
    ASSERT_TRUE(added.has_value()) << "adding the mask card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    // B: with the card.
    uint32_t w2 = 0;
    uint32_t h2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(w2, h2);
    ASSERT_FALSE(after.empty());
    ASSERT_EQ(width, w2);
    ASSERT_EQ(height, h2);

    const auto changed_at = [&](uint32_t x, uint32_t y) {
        const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
        return std::abs(static_cast<int>(before[b]) - static_cast<int>(after[b])) > 12
               || std::abs(static_cast<int>(before[b + 1U]) - static_cast<int>(after[b + 1U])) > 12
               || std::abs(static_cast<int>(before[b + 2U]) - static_cast<int>(after[b + 2U])) > 12;
    };

    // Same GUI-free upper-right scan region as the forward golden.
    const uint32_t scan_x0 = (width * 68U) / 100U;
    const uint32_t scan_y1 = (height * 62U) / 100U;

    uint32_t minx = width;
    uint32_t miny = height;
    uint32_t maxx = 0;
    uint32_t maxy = 0;
    size_t changed_total = 0;
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            if (changed_at(x, y)) {
                ++changed_total;
                minx = std::min(minx, x);
                maxx = std::max(maxx, x);
                miny = std::min(miny, y);
                maxy = std::max(maxy, y);
            }
        }
    }

    if (const auto dump = antfrastructure::environment::variable("KATAGLYPHIS_MASK_DUMP")) {
        const std::string base = *dump;
        std::vector<uint8_t> diff(before.size(), 0U);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
                const bool in_scan = (x >= scan_x0 && y < scan_y1);
                const uint8_t v = changed_at(x, y) ? 255U : 0U;
                diff[b] = v;
                diff[b + 1U] = in_scan ? v : static_cast<uint8_t>(v / 3U);
                diff[b + 2U] = in_scan ? v : static_cast<uint8_t>(v / 3U);
                diff[b + 3U] = 255U;
            }
        }
        const auto stride = static_cast<int>(width) * 4;
        stbi_write_png((base + "-before.png").c_str(), int(width), int(height), 4, before.data(), stride);
        stbi_write_png((base + "-after.png").c_str(), int(width), int(height), 4, after.data(), stride);
        stbi_write_png((base + "-diff.png").c_str(), int(width), int(height), 4, diff.data(), stride);
    }

    ASSERT_GT(changed_total, 200U)
      << "the card barely changed the upper-right region - not visible there (framing/culling)";

    const double box_area = static_cast<double>(maxx - minx + 1U) * static_cast<double>(maxy - miny + 1U);
    const double changed_fraction = static_cast<double>(changed_total) / box_area;
    GTEST_LOG_(INFO) << "RT mask card: changed " << changed_total << " px in upper-right, bbox [" << minx << "," << miny
                     << ".." << maxx << "," << maxy << "] fraction-in-box " << changed_fraction;

    // RTX 2080, 2026-10-01: 0.479 with any-hit discarding, 0.941 with the primary ray forced opaque.
    EXPECT_LT(changed_fraction, 0.70)
      << "the card footprint changed too fully in RT - cut-out texels are NOT being discarded";
    EXPECT_GT(changed_fraction, 0.15) << "the changed pixels are too sparse to be the checkerboard - check framing";
}

// A ray query has no any-hit stage, so path_tracing.slang alpha-tests each candidate itself.
TEST(GoldenRender, PathTracedMaskCardShowsItsCutout)
{
    SKIP_WITHOUT_GPU();

    // The fixture leaves metallicFactor at glTF's default 1, which the Lambertian path tracer renders black.
    const auto card = write_gltf_variant(MASK_CARD_MODEL,
      "kataglyphis_dielectric_mask_card.gltf",
      [](nlohmann::json &gltf) { gltf["materials"][0]["pbrMetallicRoughness"]["metallicFactor"] = 0.0; });
    ASSERT_TRUE(card.has_value()) << "could not write the dielectric twin of " << MASK_CARD_MODEL;

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) {
        GTEST_SKIP() << "Hardware raytracing unsupported; path tracing unavailable.";
    }

    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = true;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    // Three segments show the card as eight do, in half the time: the slab's shadow needs only one to be lit.
    renderer_vars.pathTracingMaxBounces = 3;
    // Both captures get the same accumulated history, or PT noise alone changes pixels across the card's band.
    const int history = path_traced_history(60, 8);
    const PathTracedSettle frames = path_traced_settle({ 1, 1 });
    harness.render_frames(frames.warmup + frames.settle + history);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // A: the base scene, before the card is added.
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    const glm::mat4 placement = card_placement("MASK_X", 2.5F);
    const auto added = harness.renderer->addModel(card->string(), placement);
    ASSERT_TRUE(added.has_value()) << "adding the mask card failed";
    harness.render_frames(frames.settle + history);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    // B: with the card.
    uint32_t w2 = 0;
    uint32_t h2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(w2, h2);
    ASSERT_FALSE(after.empty());
    ASSERT_EQ(width, w2);
    ASSERT_EQ(height, h2);

    const auto changed_at = [&](uint32_t x, uint32_t y) {
        const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
        return std::abs(static_cast<int>(before[b]) - static_cast<int>(after[b])) > 12
               || std::abs(static_cast<int>(before[b + 1U]) - static_cast<int>(after[b + 1U])) > 12
               || std::abs(static_cast<int>(before[b + 2U]) - static_cast<int>(after[b + 2U])) > 12;
    };

    // Same GUI-free upper-right scan region as the forward/RT goldens.
    const uint32_t scan_x0 = (width * 68U) / 100U;
    const uint32_t scan_y1 = (height * 62U) / 100U;

    // The card's checker cells survive a 3x3 erosion; the noise in the slab's interreflection-lit shadow does not.
    std::vector<bool> changed_mask(static_cast<size_t>(width) * height, false);
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            changed_mask[static_cast<size_t>(y) * width + x] = changed_at(x, y);
        }
    }
    const std::vector<bool> solid = eroded(changed_mask, width, height);
    uint32_t minx = width;
    uint32_t miny = height;
    uint32_t maxx = 0;
    uint32_t maxy = 0;
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            if (solid[static_cast<size_t>(y) * width + x]) {
                minx = std::min(minx, x);
                maxx = std::max(maxx, x);
                miny = std::min(miny, y);
                maxy = std::max(maxy, y);
            }
        }
    }
    size_t changed_total = 0;
    for (uint32_t y = miny; y <= maxy && minx <= maxx; ++y) {
        for (uint32_t x = minx; x <= maxx; ++x) {
            if (changed_mask[static_cast<size_t>(y) * width + x]) { ++changed_total; }
        }
    }

    if (const auto dump = antfrastructure::environment::variable("KATAGLYPHIS_MASK_DUMP")) {
        const std::string base = *dump;
        std::vector<uint8_t> diff(before.size(), 0U);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
                const bool in_scan = (x >= scan_x0 && y < scan_y1);
                const uint8_t v = changed_at(x, y) ? 255U : 0U;
                diff[b] = v;
                diff[b + 1U] = in_scan ? v : static_cast<uint8_t>(v / 3U);
                diff[b + 2U] = in_scan ? v : static_cast<uint8_t>(v / 3U);
                diff[b + 3U] = 255U;
            }
        }
        const auto stride = static_cast<int>(width) * 4;
        stbi_write_png((base + "-before.png").c_str(), int(width), int(height), 4, before.data(), stride);
        stbi_write_png((base + "-after.png").c_str(), int(width), int(height), 4, after.data(), stride);
        stbi_write_png((base + "-diff.png").c_str(), int(width), int(height), 4, diff.data(), stride);
    }

    ASSERT_GT(changed_total, 200U)
      << "the card barely changed the upper-right region - not visible there (framing/culling)";

    const double box_area = static_cast<double>(maxx - minx + 1U) * static_cast<double>(maxy - miny + 1U);
    const double changed_fraction = static_cast<double>(changed_total) / box_area;
    GTEST_LOG_(INFO) << "PT mask card: changed " << changed_total << " px in upper-right, bbox [" << minx << "," << miny
                     << ".." << maxx << "," << maxy << "] fraction-in-box " << changed_fraction;

    // RTX 2080, 2026-10-01: 0.346 with the ray query's alpha test, 0.627 with the query forced opaque.
    EXPECT_LT(changed_fraction, 0.49)
      << "the card footprint changed too fully in PT - cut-out texels are NOT being discarded";
    EXPECT_GT(changed_fraction, 0.15) << "the changed pixels are too sparse to be the checkerboard - check framing";
}

// The card shows its back face, so it is visible only if doubleSided reaches the per-draw cull mode.
TEST(GoldenRender, MaskCardDoubleSidedRendersFromBehind)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    // The back face faces the camera.
    const glm::mat4 placement = card_placement("MASK_X", 2.5F, 180.0F);
    const auto added = harness.renderer->addModel(MASK_CARD_MODEL, placement);
    ASSERT_TRUE(added.has_value()) << "adding the mask card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t w2 = 0;
    uint32_t h2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(w2, h2);
    ASSERT_FALSE(after.empty());
    ASSERT_EQ(width, w2);
    ASSERT_EQ(height, h2);

    const auto changed_at = [&](uint32_t x, uint32_t y) {
        const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
        return std::abs(static_cast<int>(before[b]) - static_cast<int>(after[b])) > 12
               || std::abs(static_cast<int>(before[b + 1U]) - static_cast<int>(after[b + 1U])) > 12
               || std::abs(static_cast<int>(before[b + 2U]) - static_cast<int>(after[b + 2U])) > 12;
    };

    const uint32_t scan_x0 = (width * 68U) / 100U;
    const uint32_t scan_y1 = (height * 62U) / 100U;
    uint32_t minx = width;
    uint32_t miny = height;
    uint32_t maxx = 0;
    uint32_t maxy = 0;
    size_t changed_total = 0;
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            if (changed_at(x, y)) {
                ++changed_total;
                minx = std::min(minx, x);
                maxx = std::max(maxx, x);
                miny = std::min(miny, y);
                maxy = std::max(maxy, y);
            }
        }
    }

    // Single-sided culling would leave changed_total near 0.
    ASSERT_GT(changed_total, 1500U) << "the back-facing doubleSided card is not visible - back-face culled, so "
                                       "the doubleSided flag is not reaching the per-draw cull mode";

    const double box_area = static_cast<double>(maxx - minx + 1U) * static_cast<double>(maxy - miny + 1U);
    const double changed_fraction = static_cast<double>(changed_total) / box_area;
    GTEST_LOG_(INFO) << "doubleSided card (from behind): changed " << changed_total << " px, fraction-in-box "
                     << changed_fraction;
    // And it is the cut-out checkerboard, not a solid blob or artifact.
    EXPECT_GT(changed_fraction, 0.20);
    EXPECT_LT(changed_fraction, 0.80);
}

// Culled out of the G-buffer, the card would never reach the lighting pass.
TEST(GoldenRender, MaskCardDoubleSidedRendersFromBehindDeferred)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = false;
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    const glm::mat4 placement = card_placement("MASK_X", 2.5F, 180.0F);
    const auto added = harness.renderer->addModel(MASK_CARD_MODEL, placement);
    ASSERT_TRUE(added.has_value()) << "adding the mask card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t w2 = 0;
    uint32_t h2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(w2, h2);
    ASSERT_FALSE(after.empty());
    ASSERT_EQ(width, w2);
    ASSERT_EQ(height, h2);

    const auto changed_at = [&](uint32_t x, uint32_t y) {
        const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
        return std::abs(static_cast<int>(before[b]) - static_cast<int>(after[b])) > 12
               || std::abs(static_cast<int>(before[b + 1U]) - static_cast<int>(after[b + 1U])) > 12
               || std::abs(static_cast<int>(before[b + 2U]) - static_cast<int>(after[b + 2U])) > 12;
    };

    const uint32_t scan_x0 = (width * 68U) / 100U;
    const uint32_t scan_y1 = (height * 62U) / 100U;
    size_t changed_total = 0;
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            if (changed_at(x, y)) { ++changed_total; }
        }
    }
    GTEST_LOG_(INFO) << "doubleSided card (deferred, from behind): changed " << changed_total << " px";
    ASSERT_GT(changed_total, 1500U) << "the back-facing doubleSided card is not in the deferred G-buffer - the "
                                       "geometry pass back-face culled it despite doubleSided";
}

// Sampling repeats, so a 4x UV scale tiles the 8x8 checkerboard to 32x32, far more edges per area.
TEST(GoldenRender, KhrTextureTransformTilesTheTexture)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    const glm::mat4 placement = card_placement("MASK_X", 2.5F);
    const auto added = harness.renderer->addModel(UV_TRANSFORM_MODEL, placement);
    ASSERT_TRUE(added.has_value()) << "adding the uv-transform card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    uint32_t w2 = 0;
    uint32_t h2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(w2, h2);
    ASSERT_FALSE(after.empty());
    ASSERT_EQ(width, w2);
    ASSERT_EQ(height, h2);

    // Locate the card: bounding box of changed pixels in the GUI-free upper-right.
    const auto changed_at = [&](uint32_t x, uint32_t y) {
        const size_t b = (static_cast<size_t>(y) * width + x) * 4U;
        return std::abs(static_cast<int>(before[b]) - static_cast<int>(after[b])) > 12
               || std::abs(static_cast<int>(before[b + 1U]) - static_cast<int>(after[b + 1U])) > 12
               || std::abs(static_cast<int>(before[b + 2U]) - static_cast<int>(after[b + 2U])) > 12;
    };
    const uint32_t scan_x0 = (width * 68U) / 100U;
    const uint32_t scan_y1 = (height * 62U) / 100U;
    uint32_t minx = width;
    uint32_t miny = height;
    uint32_t maxx = 0;
    uint32_t maxy = 0;
    size_t changed_total = 0;
    for (uint32_t y = 0; y < scan_y1; ++y) {
        for (uint32_t x = scan_x0; x < width; ++x) {
            if (changed_at(x, y)) {
                ++changed_total;
                minx = std::min(minx, x);
                maxx = std::max(maxx, x);
                miny = std::min(miny, y);
                maxy = std::max(maxy, y);
            }
        }
    }
    ASSERT_GT(changed_total, 500U) << "the uv-transform card is not visible in the upper-right (framing)";

    // A finely tiled checkerboard is nearly all edges; an untransformed one is not.
    const double detail = detail_fraction(after, width, height, Crop{ minx, maxx + 1U, miny, maxy + 1U });
    GTEST_LOG_(INFO) << "uv-transform card: box [" << minx << "," << miny << ".." << maxx << "," << maxy
                     << "] detail-fraction " << detail;

    // The untransformed 8x8 card measures far lower.
    EXPECT_GT(detail, 0.15)
      << "the card is not finely tiled - KHR_texture_transform scale is not reaching the sampled UV";
}

// Two half-transparent cards over an opaque one, seen from both sides, so each order is right once and wrong once.
TEST(GoldenRender, BlendCardsCompositeInDepthOrderFromBothSides)
{
    SKIP_WITHOUT_GPU();

    const auto unlit = [](std::array<double, 4> rgba, bool blend) {
        nlohmann::json material;
        material["pbrMetallicRoughness"] = { { "baseColorFactor", rgba } };
        material["doubleSided"] = true;
        material["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
        if (blend) { material["alphaMode"] = "BLEND"; }
        return material;
    };
    // Red and green overlap at x in [-0.25, 0.25] before grey backdrops; at y = 8 a red pair stands against the sky.
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_blend_cards.gltf", [&](auto &gltf) {
        make_card_scene(gltf,
          { unlit({ 0.5, 0.5, 0.5, 1.0 }, false),
            unlit({ 1.0, 0.0, 0.0, 0.5 }, true),
            unlit({ 0.0, 1.0, 0.0, 0.5 }, true),
            unlit({ 1.0, 0.0, 0.0, 1.0 }, false) },
          { { 0, { { "translation", { 0.0, 0.0, -3.0 } }, { "scale", { 8.0, 8.0, 1.0 } } } },
            { 0, { { "translation", { 0.0, 0.0, 3.0 } }, { "scale", { 8.0, 8.0, 1.0 } } } },
            { 1, { { "translation", { -0.25, 0.0, 0.0 } } } },
            { 2, { { "translation", { 0.25, 0.0, 0.5 } } } },
            { 1, { { "translation", { -0.6, 8.0, 0.0 } } } },
            { 3, { { "translation", { 0.6, 8.0, 0.0 } } } } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the blend cards";

    ScopedModelOverride cards(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // The disabled sky is one flat colour, so the card over it has one expected value.
    scene_vars.skybox_enabled = false;
    harness.render_frames(WARMUP_FRAMES);

    struct View
    {
        const char *name;
        float z;
        float yaw;
        // The colour channel of the nearer card; the other card's is 1 - near.
        int near_channel;
    };
    // Looking +Z mirrors x, so the farther card is on the left from both sides and the overlap stays centred.
    constexpr std::array<View, 2> VIEWS = { { { "front", 1.8F, -90.0F, 1 }, { "back", -1.3F, 90.0F, 0 } } };
    constexpr std::array<RasterizationMode, 2> MODES = { RasterizationMode::Forward, RasterizationMode::Deferred };

    for (const RasterizationMode mode : MODES) {
        renderer_vars.rasterizationMode = mode;
        const char *mode_name = mode == RasterizationMode::Forward ? "forward" : "deferred";
        for (const View &view : VIEWS) {
            harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, view.z));
            harness.camera->set_orientation(view.yaw, 0.0F);
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            ASSERT_FALSE(radiance.empty());

            // Near card 1.3 away, far card 1.8: only the far one covers x -0.55 at 1.8, only the near one 0.47 at 1.3.
            const uint32_t y = height / 2U;
            const uint32_t far_x = card_column(-0.55F, 1.8F, width, height);
            const uint32_t near_x = card_column(0.47F, 1.3F, width, height);
            const glm::dvec4 overlap = mean_hdr_rgba_in_square(radiance, width, width / 2U, y, 12U);
            const glm::dvec4 far_only = mean_hdr_rgba_in_square(radiance, width, far_x, y, 12U);
            const glm::dvec4 near_only = mean_hdr_rgba_in_square(radiance, width, near_x, y, 12U);
            const int near_channel = view.near_channel;
            const int far_channel = 1 - view.near_channel;
            GTEST_LOG_(INFO) << mode_name << " " << view.name << ": overlap (" << overlap.r << ", " << overlap.g << ", "
                             << overlap.b << ", " << overlap.a << "), far only (" << far_only.r << ", " << far_only.g
                             << ", " << far_only.b << "), near only (" << near_only.r << ", " << near_only.g << ", "
                             << near_only.b << ")";

            // Linear over: one card over the 0.5 grey gives 0.75 / 0.25; near over far over grey 0.625 / 0.375.
            constexpr double TOLERANCE = 0.03;
            EXPECT_NEAR(far_only[far_channel], 0.75, TOLERANCE)
              << mode_name << " " << view.name << ": the far card alone does not blend over the grey";
            EXPECT_NEAR(far_only.b, 0.25, TOLERANCE)
              << mode_name << " " << view.name << ": the grey does not show through the far card";
            EXPECT_NEAR(near_only[near_channel], 0.75, TOLERANCE)
              << mode_name << " " << view.name << ": the near card alone does not blend over the grey";
            EXPECT_NEAR(overlap[near_channel], 0.625, TOLERANCE)
              << mode_name << " " << view.name << ": the nearer card does not lie on top - the BLEND sort is off";
            EXPECT_NEAR(overlap[far_channel], 0.375, TOLERANCE)
              << mode_name << " " << view.name << ": the farther card does not show through the nearer one";
            EXPECT_NEAR(overlap.b, 0.125, TOLERANCE)
              << mode_name << " " << view.name << ": the grey does not show through both cards";
            EXPECT_GT(overlap.a, 0.99) << mode_name << " " << view.name
                                       << ": blending over an opaque pixel lowered its coverage, so post would "
                                          "composite the sky through it";
        }

        // Over the sky as over the grey: linear over the radiance sky.slang wrote, the navy it untonemaps.
        harness.camera->set_camera_position(glm::vec3(0.0F, 8.0F, 1.8F));
        harness.camera->set_orientation(-90.0F, 0.0F);
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(radiance.empty());
        const uint32_t y = height / 2U;
        const glm::dvec4 blend =
          mean_hdr_rgba_in_square(radiance, width, card_column(-0.6F, 1.8F, width, height), y, 8U);
        const glm::dvec4 opaque =
          mean_hdr_rgba_in_square(radiance, width, card_column(0.6F, 1.8F, width, height), y, 8U);
        const auto navy = static_cast<double>(Kataglyphis::cloudAmbientOfDisabledSky().top.z);
        GTEST_LOG_(INFO) << mode_name << " over the sky: BLEND card (" << blend.r << ", " << blend.g << ", " << blend.b
                         << ", " << blend.a << "), opaque card red " << opaque.r << ", sky blue " << navy;
        constexpr double SKY_TOLERANCE = 0.03;
        ASSERT_NEAR(opaque.r, 1.0, SKY_TOLERANCE)
          << mode_name << ": the opaque red card is not in view - check the placement";
        EXPECT_NEAR(blend.r, 0.5, SKY_TOLERANCE)
          << mode_name << ": a half-transparent card over the sky is not half its red";
        // Before the sky drew into the HDR target, the card blended over nothing here: blue 0 at alpha 0.5.
        EXPECT_NEAR(blend.b, 0.5 * navy, SKY_TOLERANCE) << mode_name << ": the sky's radiance does not show through";
        EXPECT_GT(blend.a, 0.99) << mode_name << ": the card over the sky is not opaque in the HDR target";
    }
}

// A 2x1 emissive texture, white then black, nearest-filtered, so each half of a card shows which UV set it sampled.
constexpr const char *WHITE_BLACK_PNG =
  "data:image/png;base64,"
  "iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAIAAAB7QOjdAAAAD0lEQVR4nGP4//8/AwMDAA74Av7Ji4P1AAAAAElFTkSuQmCC";
// The emissive card's four TEXCOORD_0 values with u mirrored, as float32 VEC2: (1,1) (0,1) (0,0) (1,0).
constexpr const char *MIRRORED_U_TEXCOORDS =
  "data:application/octet-stream;base64,AACAPwAAgD8AAAAAAACAPwAAAAAAAAAAAACAPwAAAAA=";

// TEXCOORD_1 mirrors u, so an emissive texture on set 1 lights the other half of the card in every mode.
TEST(GoldenRender, EmissiveOnTexCoord1FollowsTheSecondUvSetInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const auto emissive = [](nlohmann::json texture_info) {
        nlohmann::json material;
        material["pbrMetallicRoughness"] = {
            { "baseColorFactor", { 0.0, 0.0, 0.0, 1.0 } }, { "metallicFactor", 0.0 }, { "roughnessFactor", 1.0 }
        };
        material["emissiveFactor"] = { 1.0, 1.0, 1.0 };
        material["emissiveTexture"] = texture_info;
        material["doubleSided"] = true;
        return material;
    };
    nlohmann::json on_set1;
    on_set1["index"] = 0;
    on_set1["texCoord"] = 1;
    nlohmann::json override_to_set1;
    override_to_set1["index"] = 0;
    override_to_set1["extensions"]["KHR_texture_transform"] = { { "texCoord", 1 } };
    // Left: the TEXCOORD_0 control; centre: texCoord 1; right: texCoord 0 that KHR_texture_transform moves to 1.
    constexpr std::array<float, 3> CARD_X = { -1.2F, 0.0F, 1.2F };
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_uv1_emissive.gltf", [&](auto &gltf) {
        make_card_scene(gltf,
          { emissive({ { "index", 0 } }), emissive(on_set1), emissive(override_to_set1) },
          { { 0, { { "translation", { CARD_X[0], 0.0F, 0.0F } } } },
            { 1, { { "translation", { CARD_X[1], 0.0F, 0.0F } } } },
            { 2, { { "translation", { CARD_X[2], 0.0F, 0.0F } } } } });
        nlohmann::json buffer;
        buffer["uri"] = MIRRORED_U_TEXCOORDS;
        buffer["byteLength"] = 32;
        gltf["buffers"].push_back(buffer);
        nlohmann::json view;
        view["buffer"] = gltf["buffers"].size() - 1U;
        view["byteOffset"] = 0;
        view["byteLength"] = 32;
        view["target"] = 34962;
        gltf["bufferViews"].push_back(view);
        nlohmann::json accessor;
        accessor["bufferView"] = gltf["bufferViews"].size() - 1U;
        accessor["componentType"] = 5126;
        accessor["count"] = 4;
        accessor["type"] = "VEC2";
        gltf["accessors"].push_back(accessor);
        for (auto &mesh : gltf["meshes"]) {
            mesh["primitives"][0]["attributes"]["TEXCOORD_1"] = gltf["accessors"].size() - 1U;
        }
        gltf["images"] = nlohmann::json::array({ { { "uri", WHITE_BLACK_PNG } } });
        gltf["samplers"] = nlohmann::json::array(
          { { { "magFilter", 9728 }, { "minFilter", 9728 }, { "wrapS", 33071 }, { "wrapT", 33071 } } });
        gltf["textures"] = nlohmann::json::array({ { { "source", 0 }, { "sampler", 0 } } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_texture_transform" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the TEXCOORD_1 cards";

    ScopedModelOverride cards(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // Emission only: a lit black card would add a highlight to either half.
    scene_vars.directional_light_radiance = 0.0F;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    constexpr float DISTANCE = 3.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, DISTANCE));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool path_tracing;
    };
    std::vector<Mode> modes = { { "forward", RasterizationMode::Forward, false, false },
        { "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back({ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back({ "path traced", RasterizationMode::Forward, false, true });
    } else {
        GTEST_LOG_(INFO) << "Hardware raytracing unsupported; checking the raster modes only.";
    }

    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.path_tracing;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(radiance.empty());

        // u < 0.5 is the white texel: the -x half on TEXCOORD_0, the +x half on the mirrored TEXCOORD_1.
        std::array<double, 3> white_minus_black{};
        for (size_t card = 0; card < CARD_X.size(); ++card) {
            const uint32_t minus_x = card_column(CARD_X[card] - 0.25F, DISTANCE, width, height);
            const uint32_t plus_x = card_column(CARD_X[card] + 0.25F, DISTANCE, width, height);
            const double minus_half = mean_hdr_in_square(radiance, width, minus_x, height / 2U, 16U);
            const double plus_half = mean_hdr_in_square(radiance, width, plus_x, height / 2U, 16U);
            white_minus_black[card] = card == 0 ? minus_half - plus_half : plus_half - minus_half;
            GTEST_LOG_(INFO) << mode.name << " card " << card << ": -x half " << minus_half << ", +x half "
                             << plus_half;
        }
        EXPECT_GT(white_minus_black[0], 0.5)
          << mode.name << ": the TEXCOORD_0 control does not glow on its -x half - check the placement";
        EXPECT_GT(white_minus_black[1], 0.5)
          << mode.name << ": an emissive texture on texCoord 1 samples TEXCOORD_0 - the second UV set is ignored";
        EXPECT_GT(white_minus_black[2], 0.5) << mode.name
                                             << ": KHR_texture_transform's texCoord 1 does not move the emissive "
                                                "slot onto the second UV set";
    }
}

// Standard deviation of the mean of red, green and blue over a square of an RGBA float capture around (cx, cy).
static double hdr_stddev_in_square(const std::vector<float> &rgba, uint32_t w, uint32_t cx, uint32_t cy, uint32_t half)
{
    const double mean = mean_hdr_in_square(rgba, w, cx, cy, half);
    double sum = 0.0;
    size_t count = 0;
    for (uint32_t y = cy - half; y < cy + half; ++y) {
        for (uint32_t x = cx - half; x < cx + half; ++x) {
            const size_t base = (static_cast<size_t>(y) * w + x) * 4U;
            const double value = static_cast<double>(rgba[base] + rgba[base + 1U] + rgba[base + 2U]) / 3.0;
            sum += (value - mean) * (value - mean);
            ++count;
        }
    }
    return count > 0U ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

// glTF's LINEAR min filter reads level 0 alone, so a far, fine checkerboard aliases where a mipmapped one is grey.
TEST(GoldenRender, AMipmaplessMinFilterSamplesOnlyTheBaseLevel)
{
    SKIP_WITHOUT_GPU();

    // Unlit, so a pixel is its texel; 64 tiles of the 8x8 checkerboard put 512 texels across each 1-unit card.
    const auto checker = [](int texture) {
        nlohmann::json texture_info;
        texture_info["index"] = texture;
        texture_info["extensions"]["KHR_texture_transform"] = { { "scale", { 64.0, 64.0 } } };
        nlohmann::json material;
        material["pbrMetallicRoughness"] = { { "baseColorTexture", texture_info } };
        material["doubleSided"] = true;
        material["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
        return material;
    };
    // Left: LINEAR (9729), glTF's mipmap-less min filter; right: LINEAR_MIPMAP_LINEAR (9987), the control.
    constexpr std::array<float, 2> CARD_X = { -0.6F, 0.6F };
    const auto scene = write_gltf_variant(UV_TRANSFORM_MODEL, "kataglyphis_mipmapless_checker.gltf", [&](auto &gltf) {
        make_card_scene(gltf,
          { checker(0), checker(1) },
          { { 0, { { "translation", { CARD_X[0], 0.0F, 0.0F } } } },
            { 1, { { "translation", { CARD_X[1], 0.0F, 0.0F } } } } });
        gltf["samplers"] = nlohmann::json::array(
          { { { "magFilter", 9729 }, { "minFilter", 9729 } }, { { "magFilter", 9729 }, { "minFilter", 9987 } } });
        gltf["textures"] =
          nlohmann::json::array({ { { "source", 0 }, { "sampler", 0 } }, { { "source", 0 }, { "sampler", 1 } } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_texture_transform", "KHR_materials_unlit" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the checkerboard cards";

    ScopedModelOverride cards(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    harness.settings.scene.shadows_enabled = false;
    // About 4.4 texels a pixel: the mipmapped card samples levels 2 and 3, which are flat grey.
    constexpr float DISTANCE = 8.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, DISTANCE));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    for (const RasterizationMode mode : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        renderer_vars.rasterizationMode = mode;
        const char *mode_name = mode == RasterizationMode::Forward ? "forward" : "deferred";
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(radiance.empty());

        std::array<double, 2> spread{};
        for (size_t card = 0; card < CARD_X.size(); ++card) {
            const uint32_t x = card_column(CARD_X[card], DISTANCE, width, height);
            spread[card] = hdr_stddev_in_square(radiance, width, x, height / 2U, 24U);
            GTEST_LOG_(INFO) << mode_name << " card " << card << ": mean "
                             << mean_hdr_in_square(radiance, width, x, height / 2U, 24U) << ", spread " << spread[card];
        }
        EXPECT_LT(spread[1], 0.03) << mode_name << ": the mipmapped control is not flat grey - check the framing";
        EXPECT_GT(spread[0], 0.08) << mode_name
                                   << ": the LINEAR min filter averaged the far checkerboard to grey, so it sampled "
                                      "the mip chain glTF's mipmap-less filter must not";
    }
}

// OxidANT's cube whose only base colour is a KHR_texture_basisu UASTC ramp: red rises with u, blue falls with u + v.
std::string basisu_cube_model() { return Kataglyphis::TestSupport::oxidantGltfFixture("cube_basisu.gltf"); }

namespace {

// Red minus blue over the centre crop's left and right fifths: about -200 and +100 on the ramp, 0 on a flat colour.
double cube_ramp_spread(EngineHarness &harness, const char *mode)
{
    harness.render_frames(SETTLE_FRAMES);
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    if (frame.empty()) { return 0.0; }
    const auto mean_red_minus_blue = [&](uint32_t x0, uint32_t x1) {
        double sum = 0.0;
        size_t count = 0;
        for (uint32_t y = height / 2U - 60U; y < height / 2U + 60U; ++y) {
            for (uint32_t x = x0; x < x1; ++x) {
                const size_t base = (static_cast<size_t>(y) * width + x) * 4U;
                sum += static_cast<double>(frame[base]) - static_cast<double>(frame[base + 2U]);
                ++count;
            }
        }
        return sum / static_cast<double>(count);
    };
    const double left = mean_red_minus_blue(width / 2U - 150U, width / 2U - 90U);
    const double right = mean_red_minus_blue(width / 2U + 90U, width / 2U + 150U);
    GTEST_LOG_(INFO) << mode << ": red minus blue " << left << " left, " << right << " right";
    return std::abs(right - left);
}

// The startup cube, framed, shows its ramp in forward, deferred and, where the device traces, ray traced frames.
void expect_ramp_in_every_mode(EngineHarness &harness, const char *lost)
{
    auto &renderer_vars = harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.6F, 2.2F));
    harness.camera->set_orientation(-90.0F, -15.0F);
    EXPECT_GT(cube_ramp_spread(harness, "forward"), 80.0) << "forward: the cube shows no ramp - " << lost;
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    EXPECT_GT(cube_ramp_spread(harness, "deferred"), 80.0) << "deferred: the cube shows no ramp - " << lost;
    if (harness.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        EXPECT_GT(cube_ramp_spread(harness, "ray traced"), 80.0) << "ray traced: the cube shows no ramp - " << lost;
    }
}

}// namespace

// A KTX2-only texture drew the cube white: the bridge had no encoded image for stb, so the slot was dropped.
TEST(GoldenRender, BasisuOnlyTextureDrawsItsRampInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const std::string model = basisu_cube_model();
    ScopedModelOverride cube(model.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    expect_ramp_in_every_mode(harness, "the KTX2 is lost");
}

// The same ramp as a lossless WebP through EXT_texture_webp, the cube's only source: stb reads no WebP.
TEST(GoldenRender, WebpOnlyTextureDrawsItsRampInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const std::string model = Kataglyphis::TestSupport::oxidantGltfFixture("cube_webp.gltf");
    ScopedModelOverride cube(model.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    expect_ramp_in_every_mode(harness, "the WebP is lost");
}

// With a red PNG as its core source too, the WebP draws: a red cube's red minus blue is the same on both sides.
TEST(GoldenRender, WebpTextureDrawsInsteadOfItsPngFallback)
{
    SKIP_WITHOUT_GPU();

    const std::string model = Kataglyphis::TestSupport::oxidantGltfFixture("cube_webp_fallback.gltf");
    ScopedModelOverride cube(model.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    expect_ramp_in_every_mode(harness, "the PNG fallback drew instead of the WebP");
}

// The KTX2 arrives as the blocks its device samples, transcoded once, and draws as its RGBA8 chain does in each family.
TEST(GoldenRender, BasisTextureUploadsAsTheDevicesBlocksAndDrawsAsItsRgba8Chain)
{
    SKIP_WITHOUT_GPU();

    const std::string model = basisu_cube_model();
    ScopedModelOverride cube(model.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    const Kataglyphis::BlockSupport device_blocks = harness.renderer->sharedDevice()->getBlockSupport();

    // Load n sits 50 units along x, framed as the startup cube is, so a frame sees that cube alone.
    constexpr float kSpacing = 50.0F;
    const auto crop_of = [&](uint32_t index) {
        harness.camera->set_camera_position(glm::vec3(kSpacing * static_cast<float>(index), 0.6F, 2.2F));
        harness.camera->set_orientation(-90.0F, -15.0F);
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        std::vector<int> crop;
        if (frame.empty()) { return crop; }
        for (uint32_t y = height / 2U - 60U; y < height / 2U + 60U; ++y) {
            for (uint32_t x = width / 2U - 150U; x < width / 2U + 150U; ++x) {
                const size_t base = (static_cast<size_t>(y) * width + x) * 4U;
                for (size_t channel = 0; channel < 3U; ++channel) { crop.push_back(frame[base + channel]); }
            }
        }
        return crop;
    };
    // Red minus blue, right fifth against left: the ramp's spread, near 0 on an untextured cube.
    const auto ramp_spread = [](const std::vector<int> &crop) {
        double left = 0.0;
        double right = 0.0;
        for (size_t row = 0; row < 120U; ++row) {
            for (size_t x = 0; x < 60U; ++x) {
                const size_t l = (row * 300U + x) * 3U;
                const size_t r = (row * 300U + 240U + x) * 3U;
                left += crop[l] - crop[l + 2U];
                right += crop[r] - crop[r + 2U];
            }
        }
        return std::abs(right - left) / (120.0 * 60.0);
    };
    const auto mean_difference = [](const std::vector<int> &a, const std::vector<int> &b) {
        double sum = 0.0;
        for (size_t i = 0; i < a.size(); ++i) { sum += std::abs(a[i] - b[i]); }
        return sum / static_cast<double>(a.size());
    };
    const auto format_of = [&](uint32_t index) { return harness.scene->getTextures(index).at(0).getFormat(); };
    const auto load_with = [&](const Kataglyphis::BlockSupport &blocks, uint32_t index) {
        harness.scene->setBlockSupport(blocks);
        const glm::mat4 placed = glm::translate(glm::mat4(1.0F), glm::vec3(kSpacing * static_cast<float>(index), 0, 0));
        return harness.renderer->addModel(model, placed) == std::optional<uint32_t>(index);
    };

    const vk::Format device_format = device_blocks.bc     ? vk::Format::eBc7SrgbBlock
                                     : device_blocks.etc2 ? vk::Format::eEtc2R8G8B8A8SrgbBlock
                                     : device_blocks.astc ? vk::Format::eAstc4x4SrgbBlock
                                                          : vk::Format::eR8G8B8A8Srgb;
    EXPECT_EQ(format_of(0), device_format) << "the startup load takes the device's best block format";
    const std::vector<int> startup = crop_of(0);

    ASSERT_TRUE(load_with({}, 1)) << "the RGBA8 reference did not load";
    EXPECT_EQ(format_of(1), vk::Format::eR8G8B8A8Srgb) << "no block family sampled: RGBA8";
    const std::vector<int> rgba8 = crop_of(1);
    ASSERT_FALSE(startup.empty() || rgba8.empty());
    EXPECT_GT(ramp_spread(rgba8), 80.0) << "the RGBA8 reference shows no ramp";
    EXPECT_GT(ramp_spread(startup), 80.0) << "the startup cube shows no ramp";
    const double startup_difference = mean_difference(startup, rgba8);
    GTEST_LOG_(INFO) << "startup (" << vk::to_string(format_of(0)) << ") against RGBA8: " << startup_difference;
    EXPECT_LT(startup_difference, 3.0) << "the startup cube's blocks draw unlike the RGBA8 chain";

    struct Family
    {
        bool sampled;
        Kataglyphis::BlockSupport alone;
        vk::Format format;
    };
    const uint32_t side = device_blocks.maxSide;
    const std::array<Family, 3> families{ {
      { device_blocks.bc, { .bc = true, .maxSide = side }, vk::Format::eBc7SrgbBlock },
      { device_blocks.etc2, { .etc2 = true, .maxSide = side }, vk::Format::eEtc2R8G8B8A8SrgbBlock },
      { device_blocks.astc, { .astc = true, .maxSide = side }, vk::Format::eAstc4x4SrgbBlock },
    } };
    uint32_t next = 2;
    for (const Family &family : families) {
        if (!family.sampled) {
            GTEST_LOG_(INFO) << vk::to_string(family.format) << ": not sampled by this device";
            continue;
        }
        ASSERT_TRUE(load_with(family.alone, next)) << vk::to_string(family.format) << " did not load";
        EXPECT_EQ(format_of(next), family.format);
        const std::vector<int> drawn = crop_of(next);
        ASSERT_FALSE(drawn.empty());
        const double difference = mean_difference(drawn, rgba8);
        GTEST_LOG_(INFO) << vk::to_string(family.format) << " against RGBA8: " << difference;
        EXPECT_LT(difference, 3.0) << vk::to_string(family.format) << " draws unlike the RGBA8 chain";
        EXPECT_GT(ramp_spread(drawn), 80.0) << vk::to_string(family.format) << " shows no ramp";
        ++next;
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// glTF 3.9.2: a doubleSided back face reverses its whole tangent frame; flipping only N and B mirrored the relief.
TEST(GoldenRender, NormalMappedBackFaceFlipsItsWholeTangentFrame)
{
    SKIP_WITHOUT_GPU();

    // A white, rough dielectric whose normal map tilts every texel 45 degrees toward +T, +X on an unrotated card.
    const auto tilted =
      write_gltf_variant(NORMAL_MAP_CARD_MODEL, "kataglyphis_tilted_normal_card.gltf", [](auto &gltf) {
          auto &material = gltf["materials"][0];
          material["normalTexture"] = { { "index", 0 } };
          material["pbrMetallicRoughness"] = {
              { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } }, { "metallicFactor", 0.0 }, { "roughnessFactor", 1.0 }
          };
          gltf["images"][0]["uri"] = TILTED_NORMAL_PNG;
      });
    ASSERT_TRUE(tilted.has_value()) << "could not write the tilted normal card";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // From +X and the camera's side: the front card's mapped normal (0.71, 0, 0.71) faces it almost squarely.
    scene_vars.directional_light_direction[0] = 1.0F;
    scene_vars.directional_light_direction[1] = 0.3F;
    scene_vars.directional_light_direction[2] = 1.0F;
    renderer_vars.pathTracingSamplesPerPixel = 4;
    renderer_vars.pathTracingMaxBounces = 2;
    harness.render_frames(WARMUP_FRAMES);

    // Turned about Y, the right card shows its back face; reversed whole, its mapped normal points as the left one's.
    const glm::mat4 front =
      glm::translate(glm::mat4(1.0F), glm::vec3(-2.5F, 4.0F, 15.0F)) * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
    const glm::mat4 back = glm::translate(glm::mat4(1.0F), glm::vec3(2.5F, 4.0F, 15.0F))
                           * glm::rotate(glm::mat4(1.0F), glm::pi<float>(), glm::vec3(0.0F, 1.0F, 0.0F))
                           * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
    ASSERT_TRUE(harness.renderer->addModel(tilted->string(), front).has_value()) << "adding the front card failed";
    ASSERT_TRUE(harness.renderer->addModel(tilted->string(), back).has_value()) << "adding the back card failed";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool pathTracing;
        int frames;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false, false, SETTLE_FRAMES },
        Mode{ "deferred", RasterizationMode::Deferred, false, false, SETTLE_FRAMES } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true, false, SETTLE_FRAMES });
        modes.push_back(Mode{ "path traced", RasterizationMode::Forward, false, true, 12 });
    }
    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        harness.render_frames(mode.frames);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << mode.name;
        ASSERT_FALSE(frame.empty()) << mode.name;

        // The cards' centres project 207 px either side of the middle column.
        const uint32_t offset = (width * 207U) / WINDOW_WIDTH;
        const double front_luma = mean_luminance_in_square(frame, width, width / 2U - offset, height / 2U, 30U);
        const double back_luma = mean_luminance_in_square(frame, width, width / 2U + offset, height / 2U, 30U);
        GTEST_LOG_(INFO) << mode.name << ": front face " << front_luma << ", back face " << back_luma;

        ASSERT_GT(front_luma, 80.0) << mode.name << ": the front card is unlit - check the light or the placement";
        // A back face that kept the front's tangent turns its relief away from this light: N.L 0 against 0.98.
        EXPECT_GT(back_luma, 0.85 * front_luma)
          << mode.name << ": the back face's normal map is mirrored along its tangent - only N and B were flipped";
    }
}

// gltf_material.slang's tangent_space_normal: a texel with blue 0 (BC5) has its z rebuilt, so it shades as the full texel.
TEST(GoldenRender, TwoChannelNormalMapShadesAsItsThreeChannelTwin)
{
    SKIP_WITHOUT_GPU();

    const auto card = [](const char *file_name, const char *png) {
        return write_gltf_variant(NORMAL_MAP_CARD_MODEL, file_name, [png](auto &gltf) {
            auto &material = gltf["materials"][0];
            material["normalTexture"] = { { "index", 0 } };
            material["pbrMetallicRoughness"] = {
                { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } }, { "metallicFactor", 0.0 }, { "roughnessFactor", 1.0 }
            };
            gltf["images"][0]["uri"] = png;
        });
    };
    const auto full = card("kataglyphis_three_channel_normal_card.gltf", TILTED_NORMAL_PNG);
    const auto two = card("kataglyphis_two_channel_normal_card.gltf", TILTED_TWO_CHANNEL_NORMAL_PNG);
    ASSERT_TRUE(full.has_value() && two.has_value()) << "could not write the normal cards";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // As NormalMappedBackFaceFlipsItsWholeTangentFrame: the mapped normal (0.71, 0, 0.71) faces this light.
    scene_vars.directional_light_direction[0] = 1.0F;
    scene_vars.directional_light_direction[1] = 0.3F;
    scene_vars.directional_light_direction[2] = 1.0F;
    renderer_vars.pathTracingSamplesPerPixel = 4;
    renderer_vars.pathTracingMaxBounces = 2;
    harness.render_frames(WARMUP_FRAMES);

    const auto placed = [](float x) {
        return glm::translate(glm::mat4(1.0F), glm::vec3(x, 4.0F, 15.0F))
               * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
    };
    ASSERT_TRUE(harness.renderer->addModel(full->string(), placed(-2.5F)).has_value()) << "adding the full card failed";
    ASSERT_TRUE(harness.renderer->addModel(two->string(), placed(2.5F)).has_value()) << "adding the BC5 card failed";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool pathTracing;
        int frames;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false, false, SETTLE_FRAMES },
        Mode{ "deferred", RasterizationMode::Deferred, false, false, SETTLE_FRAMES } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true, false, SETTLE_FRAMES });
        modes.push_back(Mode{ "path traced", RasterizationMode::Forward, false, true, 12 });
    }
    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        harness.render_frames(mode.frames);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << mode.name;
        ASSERT_FALSE(frame.empty()) << mode.name;

        const uint32_t offset = (width * 207U) / WINDOW_WIDTH;
        const double full_luma = mean_luminance_in_square(frame, width, width / 2U - offset, height / 2U, 30U);
        const double two_luma = mean_luminance_in_square(frame, width, width / 2U + offset, height / 2U, 30U);
        GTEST_LOG_(INFO) << mode.name << ": three-channel card " << full_luma << ", two-channel card " << two_luma;

        ASSERT_GT(full_luma, 80.0) << mode.name
                                   << ": the three-channel card is unlit - check the light or the placement";
        // Without the rebuild the texel decodes to z = -1, a normal behind the surface that this light cannot reach.
        EXPECT_NEAR(two_luma, full_luma, 0.1 * full_luma)
          << mode.name << ": the two-channel normal map did not rebuild z from x and y";
    }
}

// glTF 3.7.4: a mirroring model matrix reverses the winding and the tangent frame's handedness, not the relief.
TEST(GoldenRender, MirroredModelKeepsItsWindingAndNormalMapRelief)
{
    SKIP_WITHOUT_GPU();

    // A white, rough, single-sided dielectric whose normal map tilts every texel 45 degrees toward -B, +Y on this card.
    const auto tilted =
      write_gltf_variant(NORMAL_MAP_CARD_MODEL, "kataglyphis_bitangent_tilted_card.gltf", [](auto &gltf) {
          auto &material = gltf["materials"][0];
          material["normalTexture"] = { { "index", 0 } };
          material["pbrMetallicRoughness"] = {
              { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } }, { "metallicFactor", 0.0 }, { "roughnessFactor", 1.0 }
          };
          material["doubleSided"] = false;
          gltf["images"][0]["uri"] = TILTED_AGAINST_BITANGENT_PNG;
      });
    ASSERT_TRUE(tilted.has_value()) << "could not write the tilted normal card";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // From above and behind the camera, in the mirror plane: the mapped normal (0, 0.71, 0.71) faces it squarely.
    scene_vars.directional_light_direction[0] = 0.0F;
    scene_vars.directional_light_direction[1] = 1.0F;
    scene_vars.directional_light_direction[2] = 1.0F;
    renderer_vars.pathTracingSamplesPerPixel = 4;
    renderer_vars.pathTracingMaxBounces = 2;
    harness.render_frames(WARMUP_FRAMES);

    // The right card is the left one scaled by -1 in x: same facing, same relief, reversed winding.
    const glm::mat4 upright =
      glm::translate(glm::mat4(1.0F), glm::vec3(-2.5F, 4.0F, 15.0F)) * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
    const glm::mat4 mirrored = glm::translate(glm::mat4(1.0F), glm::vec3(2.5F, 4.0F, 15.0F))
                               * glm::scale(glm::mat4(1.0F), glm::vec3(-2.0F, 2.0F, 2.0F));
    ASSERT_TRUE(harness.renderer->addModel(tilted->string(), upright).has_value()) << "adding the upright card failed";
    ASSERT_TRUE(harness.renderer->addModel(tilted->string(), mirrored).has_value())
      << "adding the mirrored card failed";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool pathTracing;
        int frames;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false, false, SETTLE_FRAMES },
        Mode{ "deferred", RasterizationMode::Deferred, false, false, SETTLE_FRAMES } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true, false, SETTLE_FRAMES });
        modes.push_back(Mode{ "path traced", RasterizationMode::Forward, false, true, 12 });
    }
    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        harness.render_frames(mode.frames);
        uint32_t width = 0;
        uint32_t height = 0;
        // HDR: the tonemap compresses the sun's share, and the path tracer's sky bounce alone reached 0.92 of it.
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << mode.name;
        ASSERT_FALSE(radiance.empty()) << mode.name;

        // The cards' centres project 207 px either side of the middle column.
        const uint32_t offset = (width * 207U) / WINDOW_WIDTH;
        const double upright_mean = mean_hdr_in_square(radiance, width, width / 2U - offset, height / 2U, 30U);
        const double mirrored_mean = mean_hdr_in_square(radiance, width, width / 2U + offset, height / 2U, 30U);
        GTEST_LOG_(INFO) << mode.name << ": upright card " << upright_mean << ", mirrored card " << mirrored_mean;

        ASSERT_GT(upright_mean, 0.05) << mode.name << ": the upright card is unlit - check the light or the placement";
        // Culled, the mirrored card shows what lies behind it; with its bitangent reversed, N.L is 0 against 1.
        EXPECT_NEAR(mirrored_mean, upright_mean, 0.1 * upright_mean)
          << mode.name << ": the mirrored card is culled by its reversed winding or its normal map's relief inverts";
    }
}

namespace {

// A model of the material scene, and what its card shows that the others do not.
struct PlacedCard
{
    std::string name;
    std::string path;
    glm::mat4 placement{ 1.0F };
};

struct MaterialFrame
{
    std::string name;
    std::vector<uint8_t> pixels;
};

// What one engine run of the material pipelines drew, picked and logged.
struct MaterialPipelineRun
{
    std::vector<MaterialFrame> frames;
    Kataglyphis::MaterialTextureIndexing indexing = Kataglyphis::MaterialTextureIndexing::NonUniform;
    vk::PhysicalDeviceLimits limits{};
    bool hardwareRayTracing = false;
    unsigned int punctualCastersAlphaTested = 0;
    std::vector<CapturedRecord> log;
    int validationErrors = 0;
    bool skipped = false;
};

// The unit card at `x`, `y` in front of the golden view, two units tall.
glm::mat4 upright_card(float x, float y)
{ return glm::translate(glm::mat4(1.0F), glm::vec3(x, y, 15.0F)) * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F)); }

// The rig, then each card, shadowed forward with the prepass, then all of them deferred; `knob` is the variable to set.
MaterialPipelineRun render_material_pipelines(const std::vector<PlacedCard> &cards, const char *knob)
{
    MaterialPipelineRun run;
    std::optional<ScopedEnvVar> force;
    if (knob != nullptr) { force.emplace(knob, "1"); }
    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    // Before the harness, so creating the six material pipelines counts too.
    ScopedValidationErrorCounter validation;
    const ScopedLogCapture log;
    {
        EngineHarness harness;
        if (!Kataglyphis::TestSupport::frameCaptureAvailable(harness)) {
            run.skipped = true;
            return run;
        }
        const auto device = harness.renderer->sharedDevice();
        run.indexing = device->materialTextureIndexing();
        run.limits = device->getLimits();
        run.hardwareRayTracing = device->supportsHardwareAcceleratedRRT();
        auto &renderer_vars = harness.useForwardRaster();
        // fs_depth_prepass's pipeline records only with SSAO on.
        renderer_vars.ssao_strength = 0.7F;
        // Neither fits a stage beside a draw's own textures, so asking for them must change nothing there.
        renderer_vars.bent_normals = run.indexing == Kataglyphis::MaterialTextureIndexing::DrawSet;
        renderer_vars.reflections = renderer_vars.bent_normals;
        uint32_t width = 0;
        uint32_t height = 0;
        harness.render_frames(WARMUP_FRAMES);
        run.frames.push_back({ "forward before the cards", harness.capture_frame(width, height) });
        for (const PlacedCard &card : cards) {
            EXPECT_TRUE(harness.renderer->addModel(card.path, card.placement).has_value())
              << "adding " << card.name << " failed";
            harness.render_frames(SETTLE_FRAMES);
            run.frames.push_back({ "forward with " + card.name, harness.capture_frame(width, height) });
        }
        run.punctualCastersAlphaTested = harness.renderer->punctualCastersAlphaTested();
        renderer_vars.rasterizationMode = RasterizationMode::Deferred;
        harness.render_frames(SETTLE_FRAMES);
        run.frames.push_back({ "deferred", harness.capture_frame(width, height) });
        EXPECT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost drawing the material pipelines.";
    }
    run.validationErrors = validation.errorCount();
    run.log = log.records();
    return run;
}

// Every frame of `twins` is byte for byte the default shaders' one, and every card shows in its frame.
void expect_the_default_frames(const MaterialPipelineRun &defaults, const MaterialPipelineRun &twins)
{
    EXPECT_EQ(defaults.validationErrors, 0) << "the default material pipelines logged an error";
    EXPECT_EQ(twins.validationErrors, 0) << "creating or drawing the twins' pipelines logged an error";
    ASSERT_EQ(twins.frames.size(), defaults.frames.size());
    const auto differing = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
        std::size_t count = 0;
        for (std::size_t pixel = 0; pixel < a.size() / 4U; ++pixel) {
            if (channel_delta(a, b, pixel) != 0) { ++count; }
        }
        return count;
    };
    for (std::size_t frame = 0; frame < defaults.frames.size(); ++frame) {
        const MaterialFrame &expected = defaults.frames[frame];
        ASSERT_FALSE(expected.pixels.empty()) << expected.name;
        ASSERT_EQ(twins.frames[frame].pixels.size(), expected.pixels.size()) << expected.name;
        EXPECT_EQ(differing(twins.frames[frame].pixels, expected.pixels), 0U)
          << expected.name << ": the twins drew pixels unlike the default material shaders";
        if (frame == 0 || frame + 1U == defaults.frames.size()) { continue; }
        // Control: the card reaches the compared pixels, so a twin that samples nothing would show.
        EXPECT_GT(differing(defaults.frames[frame - 1U].pixels, expected.pixels), 200U)
          << expected.name << ": the card did not change the frame";
    }
}

// The MASK card blended, with a texel of its own: a twin that sampled the MASK card's slot would draw the wrong colour.
std::optional<GltfVariant> write_blend_card(const char *file_name)
{
    return write_gltf_variant(MASK_CARD_MODEL, file_name, [](nlohmann::json &gltf) {
        gltf["images"][0]["uri"] = TILTED_NORMAL_PNG;
        gltf["materials"][0]["pbrMetallicRoughness"]["baseColorFactor"] = { 1.0, 1.0, 1.0, 0.5 };
        gltf["materials"][0]["alphaMode"] = "BLEND";
        gltf["materials"][0].erase("alphaCutoff");
    });
}

}// namespace

// llvmpipe has dynamic indexing, so the twins are valid there; one material per draw keeps each slot uniform.
TEST(GoldenRender, UniformIndexTwinsDrawTheDefaultFramesWhenEachDrawHasOneMaterial)
{
    SKIP_WITHOUT_GPU();
    using Kataglyphis::MaterialTextureIndexing;

    const auto blend_card = write_blend_card("kataglyphis_blend_texture_card.gltf");
    ASSERT_TRUE(blend_card.has_value()) << "could not write the BLEND twin of " << MASK_CARD_MODEL;
    const std::vector<PlacedCard> cards = { { "the MASK card", MASK_CARD_MODEL, panel_free_card_placement() },
        { "the BLEND card", blend_card->string(), upright_card(5.0F, 1.6F) } };

    const MaterialPipelineRun defaults = render_material_pipelines(cards, nullptr);
    if (defaults.skipped) { GTEST_SKIP() << "frame capture is unsupported here"; }
    if (defaults.indexing != MaterialTextureIndexing::NonUniform) {
        GTEST_SKIP() << "this device has no default material shaders to compare the twins against";
    }
    const MaterialPipelineRun twins = render_material_pipelines(cards, "KATAGLYPHIS_FORCE_UNIFORM_TEXTURE_INDEX");
    ASSERT_FALSE(twins.skipped);
    ASSERT_EQ(twins.indexing, MaterialTextureIndexing::Uniform)
      << "KATAGLYPHIS_FORCE_UNIFORM_TEXTURE_INDEX did not pick the *_uniform_index twins";
    expect_the_default_frames(defaults, twins);
}

// The knob leaves v3dv's missing features off at device creation, so the validation layer reports any use of them.
TEST(GoldenRender, ADeviceWithARaspberryPi5sLimitsDrawsTheDefaultFrames)
{
    SKIP_WITHOUT_GPU();
    using Kataglyphis::MaterialTextureIndexing;

    // A point light in front of the MASK card, so a cube shadow map draws its cut-out too.
    const auto mask_card =
      write_gltf_variant(MASK_CARD_MODEL, "kataglyphis_draw_set_mask_card.gltf", [](nlohmann::json &gltf) {
          gltf["extensionsUsed"].push_back("KHR_lights_punctual");
          gltf["extensions"]["KHR_lights_punctual"]["lights"].push_back(
            { { "type", "point" }, { "intensity", 60.0 }, { "range", 20.0 } });
          gltf["nodes"].push_back({ { "translation", { 0.0, 0.5, 1.0 } },
            { "extensions", { { "KHR_lights_punctual", { { "light", 0 } } } } } });
          gltf["scenes"][0]["nodes"].push_back(1);
      });
    ASSERT_TRUE(mask_card.has_value()) << "could not write the lit twin of " << MASK_CARD_MODEL;
    const auto blend_card = write_blend_card("kataglyphis_draw_set_blend_card.gltf");
    ASSERT_TRUE(blend_card.has_value()) << "could not write the BLEND twin of " << MASK_CARD_MODEL;
    // Five slots with five unlike images, so a set that swapped two of its textures would show.
    const auto every_slot_card =
      write_gltf_variant(NORMAL_MAP_CARD_MODEL, "kataglyphis_draw_set_every_slot_card.gltf", [](nlohmann::json &gltf) {
          gltf["images"] = nlohmann::json::array();
          gltf["textures"] = nlohmann::json::array();
          for (const char *image : { TILTED_TWO_CHANNEL_NORMAL_PNG,
                 TILTED_NORMAL_PNG,
                 TILTED_AGAINST_BITANGENT_PNG,
                 WHITE_BLACK_PNG,
                 ZERO_ROUGHNESS_PNG }) {
              gltf["textures"].push_back({ { "source", gltf["images"].size() }, { "sampler", 0 } });
              gltf["images"].push_back({ { "uri", image } });
          }
          nlohmann::json &material = gltf["materials"][0];
          material["pbrMetallicRoughness"]["baseColorTexture"]["index"] = 0;
          material["normalTexture"]["index"] = 1;
          material["pbrMetallicRoughness"]["metallicRoughnessTexture"]["index"] = 2;
          material["emissiveTexture"]["index"] = 3;
          material["emissiveFactor"] = { 0.2, 0.2, 0.2 };
          material["occlusionTexture"]["index"] = 4;
      });
    ASSERT_TRUE(every_slot_card.has_value()) << "could not write the card with every slot";
    // map_d is the one slot glTF has not: a white card cut out by a picture's red channel.
    const ScopedTempDir obj_dir("draw_set_map_d");
    std::error_code copy_error;
    std::filesystem::copy_file(
      sceneConfig::resolveModelPath("Textures/one_white_pixel_tex.png"), obj_dir.path() / "base.png", copy_error);
    ASSERT_FALSE(copy_error) << copy_error.message();
    std::filesystem::copy_file(sceneConfig::resolveModelPath("Models/VikingRoom/textures/viking_room.png"),
      obj_dir.path() / "mask.png",
      copy_error);
    ASSERT_FALSE(copy_error) << copy_error.message();
    std::ofstream(obj_dir.path() / "card.mtl") << "newmtl cutout\nKd 1 1 1\nmap_Kd base.png\nmap_d mask.png\n";
    std::ofstream(obj_dir.path() / "card.obj")
      << "mtllib card.mtl\nv -0.5 -0.5 0\nv 0.5 -0.5 0\nv 0.5 0.5 0\nv -0.5 0.5 0\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
         "vn 0 0 1\nusemtl cutout\nf 1/1/1 2/2/1 3/3/1\nf 1/1/1 3/3/1 4/4/1\n";

    const std::vector<PlacedCard> cards = { { "the MASK card", mask_card->string(), panel_free_card_placement() },
        { "the BLEND card", blend_card->string(), upright_card(5.0F, 1.6F) },
        { "the card with every slot", every_slot_card->string(), upright_card(5.0F, 6.4F) },
        { "the map_d card", (obj_dir.path() / "card.obj").string(), upright_card(2.6F, 6.4F) } };

    const MaterialPipelineRun defaults = render_material_pipelines(cards, nullptr);
    if (defaults.skipped) { GTEST_SKIP() << "frame capture is unsupported here"; }
    if (defaults.indexing != MaterialTextureIndexing::NonUniform) {
        GTEST_SKIP() << "this device has no default material shaders to compare the twins against";
    }
    const MaterialPipelineRun limited = render_material_pipelines(cards, "KATAGLYPHIS_FORCE_V3DV_LIMITS");
    ASSERT_FALSE(limited.skipped);
    ASSERT_EQ(limited.indexing, MaterialTextureIndexing::DrawSet)
      << "KATAGLYPHIS_FORCE_V3DV_LIMITS did not pick the *_draw_textures twins";
    EXPECT_EQ(limited.limits.maxPerStageDescriptorSampledImages, 16U);
    EXPECT_EQ(limited.limits.maxPerStageDescriptorSamplers, 24U);
    EXPECT_FALSE(limited.hardwareRayTracing) << "ray tracing needs the texture arrays, which this device has not";
    EXPECT_TRUE(std::any_of(limited.log.begin(),
      limited.log.end(),
      [](const CapturedRecord &record) {
          return record.level == spdlog::level::info && record.text.contains("no map is dropped");
      }))
      << "the log does not say what the passes bind of the device's 16 images and 24 samplers";
    EXPECT_GT(defaults.punctualCastersAlphaTested, 0U) << "no cube shadow map drew a cut-out - did the light move?";
    EXPECT_EQ(limited.punctualCastersAlphaTested, defaults.punctualCastersAlphaTested);
    expect_the_default_frames(defaults, limited);
}

namespace {

// Metres between the cards of a layered scene, so that none is in another's picture.
constexpr float LAYERED_CARD_PITCH = 10.0F;

glm::dvec3 rgb_of(const nlohmann::json &row)
{ return { row[0].get<double>(), row[1].get<double>(), row[2].get<double>() }; }

// A case of OxidANT's layered_brdf vectors, whose references an f64 model of the shaders wrote.
struct LayeredCase
{
    std::string name;
    nlohmann::json in;
    nlohmann::json out;

    // A direction of the case as the fixtures' card has it, whose normal is +Z and whose tangent is +X.
    [[nodiscard]] glm::vec3 on_card(const char *direction) const
    {
        const glm::dvec3 n = rgb_of(in["n"]);
        const glm::dvec3 t = glm::normalize(rgb_of(in["tangent"]) - n * glm::dot(n, rgb_of(in["tangent"])));
        const glm::dvec3 d = rgb_of(in[direction]);
        return { glm::dot(d, t), glm::dot(d, glm::cross(n, t)), glm::dot(d, n) };
    }

    [[nodiscard]] double of(const char *output) const { return out[output][0].get<double>(); }
};

// The vectors' cases of these names, in their order; every one of them is flat, as the card is.
std::vector<LayeredCase> layered_cases(const std::vector<std::string> &names)
{
    const auto text = Kataglyphis::TestSupport::readFileText(
      Kataglyphis::TestSupport::sharedSlangRoot() / "tests" / "vectors" / "layered_brdf.json");
    const nlohmann::json vectors = nlohmann::json::parse(text.value_or(""), nullptr, false);
    std::vector<LayeredCase> cases;
    if (vectors.is_discarded()) { return cases; }
    for (const std::string &name : names) {
        for (const nlohmann::json &row : vectors["cases"]) {
            if (row["name"] != name || row["inputs"]["n"] != row["inputs"]["vertex_normal"]) { continue; }
            cases.push_back({ name, row["inputs"], row["outputs"] });
        }
    }
    return cases;
}

// A case's material in glTF; a tangent of the other handedness turns the stretch the other way round.
nlohmann::json layered_material(const nlohmann::json &in)
{
    const nlohmann::json &lobes = in["lobes"];
    const nlohmann::json &sheen = in["sheen"];
    const nlohmann::json &albedo = in["albedo"];
    nlohmann::json material;
    auto &pbr = material["pbrMetallicRoughness"];
    pbr["baseColorFactor"] = nlohmann::json::array({ albedo[0], albedo[1], albedo[2], 1.0 });
    pbr["metallicFactor"] = in["metallic"][0];
    pbr["roughnessFactor"] = in["roughness"][0];
    auto &extensions = material["extensions"];
    extensions["KHR_materials_clearcoat"]["clearcoatFactor"] = lobes[0];
    extensions["KHR_materials_clearcoat"]["clearcoatRoughnessFactor"] = lobes[1];
    extensions["KHR_materials_sheen"]["sheenColorFactor"] = nlohmann::json::array({ sheen[0], sheen[1], sheen[2] });
    extensions["KHR_materials_sheen"]["sheenRoughnessFactor"] = sheen[3];
    extensions["KHR_materials_anisotropy"]["anisotropyStrength"] = lobes[2];
    extensions["KHR_materials_anisotropy"]["anisotropyRotation"] =
      lobes[3].get<double>() * in["tangent"][3].get<double>();
    return material;
}

nlohmann::json without_layers(nlohmann::json material)
{
    // Erasing from a material that names no extension would end the program.
    if (!material.contains("extensions")) { return material; }
    for (const char *layer : { "KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_anisotropy" }) {
        material["extensions"].erase(layer);
    }
    return material;
}

void name_layer_extensions(nlohmann::json &gltf)
{
    gltf["extensionsUsed"] = nlohmann::json::array(
      { "KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_anisotropy", "KHR_materials_specular" });
}

// Cards two units wide in one row along +X, each of its own material, so none lights or hides another.
std::optional<GltfVariant> write_layered_cards(const char *file_name, const std::vector<nlohmann::json> &materials)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&materials](auto &gltf) {
        std::vector<std::pair<size_t, nlohmann::json>> nodes;
        for (size_t card = 0; card < materials.size(); ++card) {
            const glm::vec3 centre(LAYERED_CARD_PITCH * static_cast<float>(card), 0.0F, 0.0F);
            nodes.emplace_back(card, card_node(centre, { 2.0F, 0.0F, 0.0F }, { 0.0F, 2.0F, 0.0F }));
        }
        make_card_scene(gltf, materials, nodes);
        name_layer_extensions(gltf);
        gltf["images"] = nlohmann::json::array({ { { "uri", TILTED_NORMAL_PNG } } });
        gltf["textures"] = nlohmann::json::array({ { { "source", 0 } } });
    });
}

// The mean radiance around the middle of a card, seen from two units along `v`.
glm::dvec3 radiance_of_card(EngineHarness &harness, size_t card, const glm::vec3 &v, int frames, uint32_t half)
{
    harness.camera->set_camera_position(
      glm::vec3(LAYERED_CARD_PITCH * static_cast<float>(card), 0.0F, 0.0F) + 2.0F * v);
    harness.camera->set_orientation(glm::degrees(std::atan2(-v.z, -v.x)), glm::degrees(std::asin(-v.y)));
    harness.render_frames(frames);
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
    if (radiance.size() != static_cast<size_t>(width) * height * 4U) { return glm::dvec3(-1.0); }
    return glm::dvec3(mean_hdr_rgba_in_square(radiance, width, width / 2U, height / 2U, half));
}

// A narrow view, so that all pixels of a mean look along nearly one direction.
void look_closely(EngineHarness &harness)
{
    harness.useForwardRaster().render_scale = 0.25F;
    harness.settings.scene.camera_fov = 20.0F;
    harness.settings.scene.shadows_enabled = false;
    harness.settings.renderer.pathTracingMaxBounces = 2;
}

// Under the sun alone a card sends what the vectors' layered_direct gives, and without its layers something else.
void expect_the_vectors_lobes(const char *file_name, const std::vector<std::string> &names)
{
    const std::vector<LayeredCase> cases = layered_cases(names);
    ASSERT_EQ(cases.size(), names.size()) << "a case left OxidANT's layered_brdf.json";
    std::vector<nlohmann::json> materials;
    for (const LayeredCase &layered : cases) { materials.push_back(layered_material(layered.in)); }
    for (size_t card = 0; card < cases.size(); ++card) { materials.push_back(without_layers(materials[card])); }
    const auto scene = write_layered_cards(file_name, materials);
    ASSERT_TRUE(scene.has_value()) << "could not write the layered cards";
    const std::string path = scene->string();
    const ScopedModelOverride cards(path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    look_closely(harness);
    auto &scene_vars = harness.settings.scene;
    scene_vars.directional_light_ambient = 0.0F;
    harness.settings.renderer.pathTracingSamplesPerPixel = 1;

    const auto under_its_sun = [&](size_t card, int frames) {
        const LayeredCase &layered = cases[card % cases.size()];
        const glm::dvec3 radiance = rgb_of(layered.in["radiance"]);
        const double brightest = std::max({ radiance.r, radiance.g, radiance.b });
        scene_vars.directional_light_radiance = static_cast<float>(brightest);
        for (int channel = 0; channel < 3; ++channel) {
            scene_vars.directional_light_color[channel] = static_cast<float>(radiance[channel] / brightest);
        }
        set_sun(scene_vars, layered.on_card("l"));
        return radiance_of_card(harness, card, layered.on_card("v"), frames, 3U);
    };
    for (const SkyLitMode &mode : every_mode(harness)) {
        const int frames = choose_mode(harness, mode);
        for (size_t card = 0; card < cases.size(); ++card) {
            SCOPED_TRACE(std::string(mode.name) + ", " + cases[card].name);
            const glm::dvec3 expected = rgb_of(cases[card].out["layered_direct"]);
            const glm::dvec3 lit = under_its_sun(card, frames);
            const glm::dvec3 bare = under_its_sun(card + cases.size(), frames);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            GTEST_LOG_(INFO) << mode.name << ", " << cases[card].name << ": (" << lit.r << ", " << lit.g << ", "
                             << lit.b << "), not (" << expected.r << ", " << expected.g << ", " << expected.b
                             << "); without its layers (" << bare.r << ", " << bare.g << ", " << bare.b << ")";
            double layers_share = 0.0;
            for (int channel = 0; channel < 3; ++channel) {
                EXPECT_NEAR(lit[channel], expected[channel], 0.01 * expected[channel] + 5e-4) << "channel " << channel;
                layers_share = std::max(layers_share, std::abs(bare[channel] / expected[channel] - 1.0));
            }
            EXPECT_GT(layers_share, 0.04) << "the layers change nothing here, so the case measures nothing";
        }
    }
}

}// namespace

// Clearcoat and sheen: each lobe over what the layers above it leave, in every mode as the vectors have it.
TEST(GoldenRender, ACoatAndASheenAddTheirOwnLobesUnderTheSunInEveryMode)
{
    SKIP_WITHOUT_GPU();
    expect_the_vectors_lobes("kataglyphis_coats_and_sheens.gltf",
      { "a rough coat over gold",
        "seeded layers 2",
        "seeded layers 3",
        "a blue sheen over red cloth",
        "a coat over a sheen",
        "seeded sheen 3" });
}

// Anisotropy: the round highlight is three times as bright here, and a turned or mirrored stretch differs again.
TEST(GoldenRender, AStretchedHighlightFollowsItsRotationInEveryMode)
{
    SKIP_WITHOUT_GPU();
    expect_the_vectors_lobes("kataglyphis_stretched_highlights.gltf",
      { "brushed steel",
        "brushed steel, turned by a third of a circle",
        "seeded stretch 0",
        "seeded stretch 1",
        "seeded stretch 3" });
}

// In a sky of radiance 1 a surface sends its directional albedo, and a layer takes from the base what it reflects.
TEST(GoldenRender, LayersInAUniformSkyReturnTheirAlbedoInEveryMode)
{
    SKIP_WITHOUT_GPU();

    struct SkyCard
    {
        std::string name;
        nlohmann::json material;
        glm::vec3 v;
        glm::dvec3 expected;
        double tolerance;
    };
    const std::vector<LayeredCase> cases = layered_cases({ "a smooth coat over red plastic",
      "seeded layers 5",
      "a blue sheen over red cloth",
      "a coat over a sheen",
      "seeded sheen 3",
      "brushed steel" });
    ASSERT_EQ(cases.size(), 6U) << "a case left OxidANT's layered_brdf.json";
    std::vector<SkyCard> cards;
    for (const LayeredCase &layered : cases) {
        const float up = layered.on_card("v").z;
        // Level with the horizon, so the sky and the ground each take half of every lobe.
        const glm::vec3 v(std::sqrt(1.0F - up * up), 0.0F, up);
        const glm::dvec3 layers =
          rgb_of(layered.out["sheen_albedo"]) * layered.of("coat_transmission") + glm::dvec3(layered.of("coat_albedo"));
        nlohmann::json material = layered_material(layered.in);
        material["pbrMetallicRoughness"]["baseColorFactor"] = { 1.0, 1.0, 1.0, 1.0 };
        // Only a whole metal or none sends all of a white sky back; a blend's mirror takes light that nothing scatters.
        material["pbrMetallicRoughness"]["metallicFactor"] = std::round(layered.in["metallic"][0].get<double>());
        const bool stretched = layered.in["lobes"][2].get<double>() > 0.0;
        // The shaders take a stretched lobe's energy from 32 samples, which miss by up to 0.007.
        const double tolerance = stretched ? 0.015 : 0.01;
        cards.push_back(
          { layered.name + ", on white", material, v, layers + layered.of("layers_transmission"), tolerance });
        if (stretched) { continue; }
        // Reflects nothing by itself, so its layers alone show.
        material["pbrMetallicRoughness"]["baseColorFactor"] = { 0.0, 0.0, 0.0, 1.0 };
        material["pbrMetallicRoughness"]["metallicFactor"] = 0.0;
        material["extensions"]["KHR_materials_specular"]["specularFactor"] = 0.0;
        cards.push_back({ layered.name + ", on black", material, v, layers, tolerance });
        if (layered.of("coat_albedo") <= 0.0) { continue; }
        nlohmann::json glowing = material;
        glowing["emissiveFactor"] = { 1.0, 1.0, 1.0 };
        cards.push_back(
          { layered.name + ", on a black glow", glowing, v, layers + layered.of("coat_transmission"), tolerance });
        if (layered.of("sheen_transmission") < 1.0 || up > 0.5F) { continue; }
        // The map leans the base 45 degrees towards an eye beside it: a coat that followed it would reflect far less.
        material["normalTexture"] = { { "index", 0 } };
        cards.push_back({ layered.name + ", on a leaning black", material, v, layers, tolerance });
    }

    const TempSkybox grey_sky(64, [](const glm::vec3 &) { return SkyColour{ 225, 225, 225 }; });
    ASSERT_TRUE(grey_sky.written()) << "could not write the grey skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", grey_sky.string().c_str());
    std::vector<nlohmann::json> materials;
    for (const SkyCard &card : cards) { materials.push_back(card.material); }
    const auto scene = write_layered_cards("kataglyphis_layers_in_a_sky.gltf", materials);
    ASSERT_TRUE(scene.has_value()) << "could not write the layered cards";
    const std::string path = scene->string();
    const ScopedModelOverride use_cards(path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the faces did not load, so the test measures nothing";
    look_closely(harness);
    auto &scene_vars = harness.settings.scene;
    // The Ambient lifts the photo's radiance to 1.
    const float photo = radiance_of_photo(225);
    scene_vars.directional_light_ambient = 1.0F / photo;
    // No sun: the ground it lights would come on top of the photo's own lower half.
    scene_vars.directional_light_radiance = 0.0F;
    harness.settings.renderer.pathTracingSamplesPerPixel = 4;

    for (const SkyLitMode &mode : every_mode(harness)) {
        const int frames = choose_mode(harness, mode);
        for (size_t card = 0; card < cards.size(); ++card) {
            const SkyCard &shown = cards[card];
            SCOPED_TRACE(std::string(mode.name) + ", " + shown.name);
            const glm::dvec3 lit = radiance_of_card(harness, card, shown.v, frames, 16U);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            GTEST_LOG_(INFO) << mode.name << ", " << shown.name << ": (" << lit.r << ", " << lit.g << ", " << lit.b
                             << "), not (" << shown.expected.r << ", " << shown.expected.g << ", " << shown.expected.b
                             << ")";
            for (int channel = 0; channel < 3; ++channel) {
                EXPECT_NEAR(lit[channel], shown.expected[channel], shown.tolerance) << "channel " << channel;
            }
        }
    }
}

// The G-buffer holds no layers, so deferred draws such surfaces again: the same ones, behind and before the plain ones.
TEST(GoldenRender, DeferredDrawsLayeredSurfacesAsForwardDoes)
{
    SKIP_WITHOUT_GPU();

    const auto write_scene = [](const char *file_name, bool layered) {
        return write_gltf_variant(MASK_CARD_MODEL, file_name, [layered](auto &gltf) {
            const auto surface = [](std::array<double, 4> color, double metallic, double roughness) {
                nlohmann::json material;
                material["pbrMetallicRoughness"] = {
                    { "baseColorFactor", color }, { "metallicFactor", metallic }, { "roughnessFactor", roughness }
                };
                material["doubleSided"] = true;
                return material;
            };
            nlohmann::json coated = surface({ 0.7, 0.1, 0.1, 1.0 }, 0.0, 0.8);
            coated["extensions"]["KHR_materials_clearcoat"] = { { "clearcoatFactor", 1.0 },
                { "clearcoatRoughnessFactor", 0.25 } };
            const nlohmann::json plain = surface({ 0.2, 0.6, 0.3, 1.0 }, 0.0, 0.6);
            nlohmann::json brushed = surface({ 0.9, 0.8, 0.6, 1.0 }, 1.0, 0.4);
            brushed["extensions"]["KHR_materials_anisotropy"] = { { "anisotropyStrength", 0.8 },
                { "anisotropyRotation", 0.6 } };
            nlohmann::json cloth = gltf["materials"][0];
            cloth["extensions"]["KHR_materials_sheen"] = { { "sheenColorFactor", { 0.2, 0.4, 0.9 } },
                { "sheenRoughnessFactor", 0.6 } };
            nlohmann::json glass = surface({ 0.2, 0.2, 0.9, 0.4 }, 0.0, 0.5);
            glass["alphaMode"] = "BLEND";
            glass["extensions"]["KHR_materials_clearcoat"] = { { "clearcoatFactor", 1.0 } };
            std::vector<nlohmann::json> materials{ coated, plain, brushed, cloth, glass };
            if (!layered) {
                for (nlohmann::json &material : materials) { material = without_layers(material); }
            }
            const glm::vec3 up(0.0F, 1.6F, 0.0F);
            make_card_scene(gltf,
              materials,
              { { 0U, card_node({ 0.0F, 0.0F, 0.0F }, { 5.0F, 0.0F, 0.0F }, { 0.0F, 3.0F, 0.0F }) },
                { 1U, card_node({ -1.2F, 0.2F, 0.6F }, { 1.6F, 0.0F, 0.5F }, up) },
                { 2U, card_node({ -0.4F, -0.3F, 1.0F }, { 1.2F, 0.0F, -0.4F }, up) },
                { 3U, card_node({ 0.9F, 0.3F, 0.8F }, { 1.4F, 0.0F, 0.3F }, up) },
                { 4U, card_node({ 1.5F, -0.4F, 1.2F }, { 1.0F, 0.0F, 0.0F }, up) } });
            name_layer_extensions(gltf);
        });
    };
    struct Frames
    {
        std::vector<float> forward;
        std::vector<float> deferred;
        // Drawn by indirect calls, whose fragments find their material through entry points of their own.
        std::vector<float> forward_culled;
        std::vector<float> deferred_culled;
        // Beside the rays that light deferred's other surfaces, and without any occlusion.
        std::vector<float> deferred_traced;
        std::vector<float> deferred_open;
    };
    const auto draw = [&write_scene](const char *file_name, bool layered) -> std::optional<Frames> {
        const auto scene = write_scene(file_name, layered);
        if (!scene) { return std::nullopt; }
        const std::string path = scene->string();
        const ScopedModelOverride use_scene(path.c_str());
        EngineHarness harness;
        if (!Kataglyphis::TestSupport::frameCaptureAvailable(harness)) { return Frames{}; }
        ScopedValidationErrorCounter validation_errors;
        set_sun(harness.settings.scene, glm::normalize(glm::vec3(0.4F, 0.5F, 0.8F)));
        harness.settings.renderer.ssao_strength = 0.7F;
        harness.settings.renderer.ssao_radius = 1.0F;
        harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 4.5F));
        harness.camera->set_orientation(-90.0F, 0.0F);
        auto &renderer_vars = harness.useForwardRaster();
        const auto capture = [&harness, &renderer_vars](RasterizationMode mode, bool culls) {
            renderer_vars.rasterizationMode = mode;
            renderer_vars.occlusion_culling_enabled = culls;
            harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);
            EXPECT_EQ(harness.feedback.visibility.occlusion_considered > 0U, culls) << "the switch did nothing";
            uint32_t width = 0;
            uint32_t height = 0;
            return harness.capture_hdr_frame(width, height);
        };
        Frames frames;
        frames.forward = capture(RasterizationMode::Forward, false);
        frames.deferred = capture(RasterizationMode::Deferred, false);
        if (harness.feedback.offersOcclusionCulling) {
            frames.forward_culled = capture(RasterizationMode::Forward, true);
            frames.deferred_culled = capture(RasterizationMode::Deferred, true);
        }
        if (layered && harness.feedback.offersTracedOcclusion) {
            renderer_vars.traced_shadows = true;
            renderer_vars.traced_ao = true;
            frames.deferred_traced = capture(RasterizationMode::Deferred, false);
            renderer_vars.traced_shadows = false;
            renderer_vars.traced_ao = false;
            renderer_vars.ssao_strength = 0.0F;
            frames.deferred_open = capture(RasterizationMode::Deferred, false);
        }
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        EXPECT_EQ(validation_errors.errorCount(), 0) << file_name << " logged a validation error";
        return frames;
    };
    const auto layered = draw("kataglyphis_layered_scene.gltf", true);
    const auto plain = draw("kataglyphis_unlayered_scene.gltf", false);
    ASSERT_TRUE(layered && plain) << "could not write the scenes";
    if (layered->forward.empty()) { GTEST_SKIP() << "frame capture is unsupported here"; }
    const double off = differing_share(layered->forward, layered->deferred);
    const double plain_off = differing_share(plain->forward, plain->deferred);
    const double layers = differing_share(layered->forward, plain->forward);
    GTEST_LOG_(INFO) << off << " of the pixels differ between the raster paths, " << plain_off
                     << " without layers, which change " << layers;
    EXPECT_LT(off, 0.002) << "deferred draws the layered surfaces unlike forward";
    EXPECT_LT(plain_off, 0.002) << "the paths differ without layers already";
    EXPECT_GT(layers, 0.2) << "the layers hardly show, so the test measures nothing";
    if (!layered->forward_culled.empty()) {
        EXPECT_EQ(differing_share(layered->forward, layered->forward_culled), 0.0) << "forward's indirect draws differ";
        EXPECT_EQ(differing_share(layered->deferred, layered->deferred_culled), 0.0)
          << "deferred's indirect draws differ";
    }
    if (layered->deferred_traced.empty()) { return; }
    // Black but where the layers show: the rays light the other surfaces, whose picture may change.
    const auto on_layers = [&](std::vector<float> frame) {
        for (std::size_t i = 0; i + 3U < frame.size(); i += 4U) {
            float change = 0.0F;
            for (std::size_t c = i; c < i + 3U; ++c) {
                change = std::max(change, std::abs(layered->deferred[c] - plain->deferred[c]));
            }
            if (change < 0.01F) { std::fill_n(frame.begin() + static_cast<std::ptrdiff_t>(i), 4, 0.0F); }
        }
        return frame;
    };
    const std::vector<float> with_maps = on_layers(layered->deferred);
    EXPECT_GT(differing_share(with_maps, on_layers(layered->deferred_open)), 0.0) << "SSAO does not reach the layers";
    EXPECT_EQ(differing_share(with_maps, on_layers(layered->deferred_traced)), 0.0)
      << "layered surfaces lose SSAO or their shadows beside the traced ones";
}

// Every texture paid a staging buffer and a fence-waited submit of its own; a model's now share the staging ring's one.
TEST(Integration, AModelsTexturesUploadThroughOneStagingRingSubmit)
{
    SKIP_WITHOUT_GPU();

    // Three slots: the cube's base colour plus a normal and a metallic-roughness image of their own.
    const auto three = write_gltf_variant(
      "Models/GltfTest/cube_textured.gltf", "kataglyphis_three_texture_cube.gltf", [](nlohmann::json &gltf) {
          gltf["images"].push_back({ { "uri", TILTED_NORMAL_PNG } });
          gltf["images"].push_back({ { "uri", ZERO_ROUGHNESS_PNG } });
          gltf["textures"].push_back({ { "source", 1 }, { "sampler", 0 } });
          gltf["textures"].push_back({ { "source", 2 }, { "sampler", 0 } });
          gltf["materials"][0]["normalTexture"] = { { "index", 1 } };
          gltf["materials"][0]["pbrMetallicRoughness"]["metallicRoughnessTexture"] = { { "index", 2 } };
      });
    ASSERT_TRUE(three.has_value()) << "could not write the three-texture cube";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = static_cast<uint32_t>(device->getQueueFamilies().graphics_family);
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    Kataglyphis::GltfLoader loader(device, pool.get());
    const std::shared_ptr<Kataglyphis::Model> model = loader.loadModel(three->string());
    ASSERT_NE(model, nullptr) << "the three-texture cube did not load";
    ASSERT_EQ(model->getTextureCount(), 3U) << "the variant does not hold three texture slots";
    EXPECT_EQ(loader.getUploadSubmits(), 1U) << "the model's textures took a submit each";
    for (std::size_t slot = 0; slot < model->getTextures().size(); ++slot) {
        Kataglyphis::Texture &texture = model->getTextures()[slot];
        EXPECT_TRUE(texture.hasImageView()) << "slot " << slot << " has no view: its batched submit failed";
        EXPECT_EQ(texture.getMipLevel(), loader.getTextures()[slot].levelCount)
          << "slot " << slot << " lost levels of its chain in the ring";
    }
    model->cleanUp();
}

// Each mesh paid a staging buffer and a fence-waited submit per buffer, and held its own copy of the model's materials.
TEST(Integration, AModelsMeshesUploadInTheSubmitItsTexturesTake)
{
    SKIP_WITHOUT_GPU();

    constexpr std::size_t kMeshes = 4;
    const auto quad = write_gltf_variant(
      "Models/GltfTest/cube_textured.gltf", "kataglyphis_four_mesh_cube.gltf", [](nlohmann::json &gltf) {
          const nlohmann::json primitive = gltf["meshes"][0]["primitives"][0];
          for (std::size_t copy = 1; copy < kMeshes; ++copy) { gltf["meshes"][0]["primitives"].push_back(primitive); }
      });
    ASSERT_TRUE(quad.has_value()) << "could not write the four-mesh cube";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = static_cast<uint32_t>(device->getQueueFamilies().graphics_family);
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    Kataglyphis::GltfLoader loader(device, pool.get());
    const std::uint64_t submits_before =
      Kataglyphis::VulkanRendererInternals::CommandBufferManager::singleUseSubmitCount();
    const std::shared_ptr<Kataglyphis::Model> model = loader.loadModel(quad->string());
    const std::uint64_t submits =
      Kataglyphis::VulkanRendererInternals::CommandBufferManager::singleUseSubmitCount() - submits_before;
    ASSERT_NE(model, nullptr) << "the four-mesh cube did not load";
    ASSERT_EQ(model->getMeshCount(), kMeshes) << "the variant does not hold four meshes";
    EXPECT_EQ(submits, 1U) << "the load paid a submit per buffer or per texture instead of one for the model";
    EXPECT_EQ(loader.getUploadSubmits(), 1U);
    for (std::size_t mesh = 0; mesh < kMeshes; ++mesh) {
        const auto &description = model->getMesh(mesh)->getObjectDescription();
        EXPECT_TRUE(static_cast<bool>(model->getMesh(mesh)->getVertexBuffer()))
          << "mesh " << mesh << " has no vertex buffer";
        EXPECT_TRUE(static_cast<bool>(model->getMesh(mesh)->getIndexBuffer()))
          << "mesh " << mesh << " has no index buffer";
        if (device->supportsBufferDeviceAddress()) {
            EXPECT_NE(description.vertex_address, 0U) << "mesh " << mesh << "'s vertex address is unset";
            EXPECT_NE(description.material_address, 0U) << "mesh " << mesh << "'s material address is unset";
            EXPECT_EQ(description.material_address, model->getMesh(0)->getObjectDescription().material_address)
              << "mesh " << mesh << " holds a copy of the model's materials";
        }
    }
    model->cleanUp();
}

#ifndef NDEBUG
// One past a mesh's last material lay in the next mesh's vertices, a read GPU-AV has nothing to say about.
TEST(Integration, NoBufferStartsWithinAMaterialOfAMaterialsBuffersEnd)
{
    SKIP_WITHOUT_GPU();

    constexpr std::size_t kMeshes = 4;
    const auto cubes = write_gltf_variant(
      "Models/GltfTest/cube_textured.gltf", "kataglyphis_four_mesh_gap_cube.gltf", [](nlohmann::json &gltf) {
          const nlohmann::json primitive = gltf["meshes"][0]["primitives"][0];
          for (std::size_t copy = 1; copy < kMeshes; ++copy) { gltf["meshes"][0]["primitives"].push_back(primitive); }
      });
    ASSERT_TRUE(cubes.has_value()) << "could not write the four-mesh cube";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    if (!device->supportsBufferDeviceAddress()) { GTEST_SKIP() << "the device gives buffers no address"; }
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = static_cast<uint32_t>(device->getQueueFamilies().graphics_family);
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    Kataglyphis::GltfLoader loader(device, pool.get());
    ASSERT_TRUE(loader.parseCpu(cubes->string())) << "the four-mesh cube did not parse";
    // The upload empties the loader.
    const std::size_t materials = loader.getMaterials().size();
    ASSERT_GT(materials, 0U);
    const std::shared_ptr<Kataglyphis::Model> model = loader.uploadParsed();
    ASSERT_NE(model, nullptr) << "the four-mesh cube did not upload";
    ASSERT_EQ(model->getMeshCount(), kMeshes) << "the variant does not hold four meshes";
    std::vector<std::uint64_t> starts;
    for (std::size_t mesh = 0; mesh < kMeshes; ++mesh) {
        const auto &description = model->getMesh(mesh)->getObjectDescription();
        starts.insert(starts.end(),
          { description.vertex_address,
            description.index_address,
            description.material_index_address,
            description.material_address });
    }
    for (std::size_t mesh = 0; mesh < kMeshes; ++mesh) {
        const std::uint64_t end =
          model->getMesh(mesh)->getObjectDescription().material_address + materials * sizeof(ObjMaterial);
        for (const std::uint64_t start : starts) {
            EXPECT_FALSE(start >= end && start < end + sizeof(ObjMaterial))
              << "a buffer starts " << start - end << " bytes behind mesh " << mesh << "'s materials";
        }
    }
    model->cleanUp();
}
#endif

// Each fill was fence-waited on the graphics queue, so a load waited out the frames in flight ahead of it.
TEST(Integration, AModelUploadSubmitsWithoutTheCpuWaitingForTheGpu)
{
    SKIP_WITHOUT_GPU();

    const auto quad = write_gltf_variant(
      "Models/GltfTest/cube_textured.gltf", "kataglyphis_four_mesh_upload_cube.gltf", [](nlohmann::json &gltf) {
          const nlohmann::json primitive = gltf["meshes"][0]["primitives"][0];
          for (int copy = 1; copy < 4; ++copy) { gltf["meshes"][0]["primitives"].push_back(primitive); }
      });
    ASSERT_TRUE(quad.has_value()) << "could not write the four-mesh cube";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    // Frames in flight ahead of the upload, as when a load lands mid-session.
    harness.render_frames(3);
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
    Kataglyphis::GltfLoader loader(device, pool.get());
    loader.setUploadQueue(&queue);
    ASSERT_TRUE(loader.parseCpu(quad->string())) << "the four-mesh cube did not parse";
    const std::uint64_t fences_before =
      Kataglyphis::VulkanRendererInternals::CommandBufferManager::singleUseSubmitCount();
    const std::uint64_t submits_before = queue.submitCount();
    const std::uint64_t waits_before = queue.hostWaitCount();
    const std::shared_ptr<Kataglyphis::Model> model = loader.uploadParsed();
    ASSERT_NE(model, nullptr) << "the four-mesh cube did not upload";
    EXPECT_EQ(Kataglyphis::VulkanRendererInternals::CommandBufferManager::singleUseSubmitCount() - fences_before, 0U)
      << "the upload waited on a fence";
    EXPECT_EQ(queue.hostWaitCount() - waits_before, 0U) << "the upload waited for the GPU";
    EXPECT_EQ(queue.submitCount() - submits_before, 1U) << "the model's buffers and texture took more than one fill";
    EXPECT_EQ(loader.getUploadSubmits(), 1U);
    ASSERT_EQ(model->getMeshCount(), 4U);
    for (std::size_t slot = 0; slot < model->getTextures().size(); ++slot) {
        EXPECT_TRUE(model->getTextures()[slot].hasImageView()) << "slot " << slot << "'s fill failed";
    }

    // Released at once: cleanUp waits for the fill instead of freeing what its copies write.
    model->cleanUp();
    harness.render_frame();
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The scene's own loads, the startup parse's and a replace's, go through the renderer's queue and never wait.
TEST(Integration, AnAsyncLoadLandsWithoutTheCpuWaitingForItsUpload)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    harness.render_frames(3);
    Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
    EXPECT_GE(queue.submitCount(), 1U) << "the startup load did not upload through the renderer's queue";
    const std::uint64_t submits_before = queue.submitCount();
    const std::uint64_t waits_before = queue.hostWaitCount();

    harness.scene->beginModelReplaceAsync("Models/GltfTest/cube_textured.gltf");
    harness.wait_for_model();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(harness.scene->getModelCount(), 1U) << "the replace did not land";
    // Two submits: the model, then its object descriptions and lights (create_object_description_buffer).
    EXPECT_EQ(queue.submitCount() - submits_before, 2U)
      << "the replace did not upload its model and descriptions through the renderer's queue";
    EXPECT_EQ(queue.hostWaitCount() - waits_before, 0U) << "the replace waited for the GPU";
    // Past the frames in flight the replaced rig is released, and with it nothing the upload still writes.
    harness.render_frames(4);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The split hand-over against a fence-waited fill, the one route every device takes alike, llvmpipe split too.
TEST(Integration, AFillHandedOverInASubmitOfItsOwnDrawsAsAFenceWaitedFillDoes)
{
    SKIP_WITHOUT_GPU();

    {
        ScopedModelOverride rig(SHADOW_RIG_MODEL);
        EngineHarness probe;
        SKIP_WITHOUT_FRAME_CAPTURE(probe);
    }
    const auto draw_card = [](bool through_queue, std::vector<uint8_t> &before) {
        ScopedModelOverride rig(SHADOW_RIG_MODEL);
        EngineHarness harness;
        harness.useForwardRaster();
        Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
        queue.splitSubmitsForTesting(true);
        harness.render_frames(3);
        if (!through_queue) { harness.scene->setUploadQueue({}); }
        uint32_t width = 0;
        uint32_t height = 0;
        before = harness.capture_frame(width, height);
        const std::uint64_t submits_before = queue.submitCount();
        const std::uint64_t waits_before = queue.hostWaitCount();
        EXPECT_TRUE(harness.renderer->addModel(UV_TRANSFORM_MODEL, panel_free_card_placement()).has_value())
          << "the textured card did not load";
        // Through the queue: the model, then the object descriptions. Fenced: the object descriptions only.
        EXPECT_EQ(queue.submitCount() - submits_before, through_queue ? 2U : 1U)
          << (through_queue ? "the card did not upload through the queue" : "the fenced card's model used the queue");
        EXPECT_EQ(queue.hostWaitCount(), waits_before) << "the split submit waited for the GPU";
        harness.render_frames(3);
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        return harness.capture_frame(width, height);
    };

    std::vector<uint8_t> before;
    const std::vector<uint8_t> fenced = draw_card(false, before);
    ASSERT_FALSE(fenced.empty());
    std::vector<uint8_t> split_before;
    const std::vector<uint8_t> split = draw_card(true, split_before);
    ASSERT_EQ(split.size(), fenced.size());
    ASSERT_EQ(before.size(), fenced.size());

    std::size_t card_pixels = 0;
    std::size_t differing = 0;
    for (std::size_t pixel = 0; pixel < fenced.size() / 4U; ++pixel) {
        if (channel_delta(before, fenced, pixel) != 0) { ++card_pixels; }
        if (channel_delta(split, fenced, pixel) != 0) { ++differing; }
    }
    // Control: the card reaches the compared pixels, so a texture the hand-over left unwritten would show.
    EXPECT_GT(card_pixels, 200U) << "the card did not change the frame";
    EXPECT_EQ(differing, 0U) << "the split hand-over drew the card unlike the fence-waited fill";
}

namespace {
// Holds the graphics queue until opened, at scope exit at the latest, so a failed assertion cannot hang the teardown.
class QueueGate
{
  public:
    explicit QueueGate(const Kataglyphis::VulkanDevice &in_device) : device(in_device)
    {
        vk::SemaphoreTypeCreateInfo type{ vk::SemaphoreType::eTimeline, 0 };
        vk::SemaphoreCreateInfo info{};
        info.pNext = &type;
        auto [result, created] = device.getLogicalDevice().createSemaphoreUnique(info);
        if (result != vk::Result::eSuccess) { return; }
        const vk::SemaphoreSubmitInfo wait{ created.get(), 1, vk::PipelineStageFlagBits2::eAllCommands };
        vk::SubmitInfo2 gated{};
        gated.waitSemaphoreInfoCount = 1;
        gated.pWaitSemaphoreInfos = &wait;
        if (device.getGraphicsQueue().submit2(gated) == vk::Result::eSuccess) { semaphore = std::move(created); }
    }
    QueueGate(const QueueGate &) = delete;
    QueueGate &operator=(const QueueGate &) = delete;
    QueueGate(QueueGate &&) = delete;
    QueueGate &operator=(QueueGate &&) = delete;
    ~QueueGate() { open(); }

    [[nodiscard]] bool held() const { return static_cast<bool>(semaphore) && !opened; }
    void open()
    {
        if (!held()) { return; }
        opened = true;
        std::ignore = device.getLogicalDevice().signalSemaphore(vk::SemaphoreSignalInfo{ semaphore.get(), 1 });
    }

  private:
    const Kataglyphis::VulkanDevice &device;
    vk::UniqueSemaphore semaphore;
    bool opened = false;
};
}// namespace

namespace {
using Kataglyphis::TestSupport::DispatchFault;
using Kataglyphis::TestSupport::ScopedDispatchFault;
}// namespace

// The line a GPU host reads to confirm its route named neither the route nor the two families.
TEST(Integration, TheStartupLogNamesTheUploadRouteAndBothQueueFamilies)
{
    SKIP_WITHOUT_GPU();

    const Kataglyphis::TestSupport::ScopedLogCapture capture;
    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    const Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
    EXPECT_EQ(queue.families().uploadFamily, device->getUploadQueueFamily());
    EXPECT_EQ(queue.families().graphicsFamily, device->getGraphicsQueueFamily());

    const std::vector<vk::QueueFamilyProperties> families = device->getPhysicalDevice().getQueueFamilyProperties();
    ASSERT_LT(device->getUploadQueueFamily(), families.size());
    const vk::QueueFlags upload_flags = families[device->getUploadQueueFamily()].queueFlags;
    Kataglyphis::UploadRouteKind expected = Kataglyphis::UploadRouteKind::GraphicsQueue;
    if (device->getUploadQueueFamily() != device->getGraphicsQueueFamily()) {
        EXPECT_FALSE(upload_flags & vk::QueueFlagBits::eGraphics) << "the upload family is a graphics one";
        expected = (upload_flags & vk::QueueFlagBits::eCompute) ? Kataglyphis::UploadRouteKind::ComputeFamily
                                                                : Kataglyphis::UploadRouteKind::TransferFamily;
    }
    EXPECT_EQ(queue.route(), expected);

    const std::string line = Kataglyphis::uploadRouteLine(
      expected, Kataglyphis::UploadOwnership{ device->getUploadQueueFamily(), device->getGraphicsQueueFamily() });
    const std::vector<Kataglyphis::TestSupport::CapturedRecord> records = capture.records();
    const auto logged = std::find_if(
      records.begin(), records.end(), [](const auto &record) { return record.text.starts_with("Uploads run on "); });
    ASSERT_NE(logged, records.end()) << "the renderer logged no upload route";
    EXPECT_EQ(logged->level, spdlog::level::info);
    EXPECT_EQ(logged->text, line);
}

// A ring wait that ends without the copies, as on a lost device, recursed until the stack overflowed.
TEST(Integration, AFillWhoseRingWaitEndsEarlyTakesANewRingInsteadOfWaitingAgain)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    harness.render_frames(2);
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    constexpr std::size_t kBuffers = 4;
    constexpr vk::DeviceSize kBytes = 4096;
    Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
    // Split, so an upload family's copies still wait for their acquire behind the gate.
    queue.splitSubmitsForTesting(true);
    // A timeout returns eTimeout, which vulkan.hpp's enhanced wait accepts; a lost device's result it asserts on.
    for (const bool lost : { false, true }) {
        SCOPED_TRACE(lost ? "the wait reports a lost device" : "the wait times out");
        const Kataglyphis::TestSupport::ScopedLogCapture capture;
        std::vector<Kataglyphis::VulkanBuffer> targets(kBuffers);
        QueueGate gate(*device);
        ASSERT_TRUE(gate.held()) << "the gate was not submitted";
        const std::uint64_t waits_before = queue.hostWaitCount();
        {
            // An early return restores the wait, which the queue's teardown needs to outlast the gated copies.
            const std::unique_ptr<Kataglyphis::UploadQueue, void (*)(Kataglyphis::UploadQueue *)> restore(
              &queue, [](Kataglyphis::UploadQueue *owner) {
                  owner->waitTimeoutForTesting(std::numeric_limits<std::uint64_t>::max());
              });
            Kataglyphis::UploadBatch batch(device, pool.get(), kBytes, &queue);
            {
                std::optional<ScopedDispatchFault> fault;
                if (lost) {
                    fault.emplace(DispatchFault::Wait, 0, VK_ERROR_DEVICE_LOST);
                } else {
                    queue.waitTimeoutForTesting(0);
                }
                for (std::size_t index = 0; index < kBuffers; ++index) {
                    targets[index].create(device,
                      "early ring wait target",
                      kBytes,
                      vk::BufferUsageFlagBits::eTransferDst,
                      vk::MemoryPropertyFlagBits::eDeviceLocal);
                    const std::span<std::byte> staged = batch.stageBuffer(targets[index].getBuffer(), kBytes);
                    ASSERT_EQ(staged.size(), kBytes) << "fill " << index << " got no ring";
                    std::fill(staged.begin(), staged.end(), std::byte{ 1 });
                }
                ASSERT_TRUE(batch.finish());
                if (fault) { EXPECT_GE(fault->calls(), 1) << "no wait reached the lost device"; }
            }
            EXPECT_EQ(queue.ringsInFlight(), kBuffers) << "a ring was reused while the gate held its copies";
            EXPECT_GE(queue.hostWaitCount() - waits_before, kBuffers - Kataglyphis::UploadQueue::kMaxRingsInFlight)
              << "the fills past the bound did not wait first";
            EXPECT_GE(capture.errorCount("UploadQueue: waiting for fill"), 1U) << "the failed wait was not reported";
            queue.waitTimeoutForTesting(std::numeric_limits<std::uint64_t>::max());
            gate.open();
            batch.ticket().wait();
        }
        queue.collect();
        EXPECT_EQ(queue.ringsInFlight(), 0U);
    }
    queue.splitSubmitsForTesting(false);
    harness.render_frame();
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// vulkan.hpp's enhanced calls assert on a failure without exceptions, so a fill's own error paths never ran.
TEST(Integration, AFillWhoseVulkanCallFailsReportsItAndLeavesNothingPending)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    harness.render_frames(2);
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    struct Case
    {
        const char *name;
        bool split;
        DispatchFault fault;
        int failCall;
        const char *error;
        // The copies were submitted before the failure.
        bool copiesSubmitted;
    };
    // Split, finish records the acquire first: its allocate, begin and end, then the copies' end and two submits.
    const std::array<Case, 8> cases{ {
      { "the acquire's allocate", true, DispatchFault::Allocate, 1, "no command buffer for the upload acquire", false },
      { "the acquire's begin", true, DispatchFault::Begin, 1, "the upload acquire did not begin", false },
      { "the acquire's end", true, DispatchFault::End, 1, "the upload acquire did not end", false },
      { "the split copies' end", true, DispatchFault::End, 2, "the upload fill did not end", false },
      { "the split copies' submit", true, DispatchFault::Submit, 1, "a fill's submit failed", false },
      { "the acquire's submit", true, DispatchFault::Submit, 2, "a fill's submit failed", true },
      { "the copies' end", false, DispatchFault::End, 1, "the upload fill did not end", false },
      { "the copies' submit", false, DispatchFault::Submit, 1, "a fill's submit failed", false },
    } };
    Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
    for (const Case &tested : cases) {
        // An upload family always splits: there an unsplit fill, which records no acquire, cannot be made.
        if (!tested.split && queue.usesUploadFamily()) { continue; }
        SCOPED_TRACE(tested.name);
        queue.splitSubmitsForTesting(tested.split);
        const Kataglyphis::TestSupport::ScopedLogCapture capture;
        const std::uint64_t submits_before = queue.submitCount();
        const std::uint64_t waits_before = queue.hostWaitCount();
        Kataglyphis::VulkanBuffer target;
        target.create(device,
          "failed fill target",
          256,
          vk::BufferUsageFlagBits::eTransferDst,
          vk::MemoryPropertyFlagBits::eDeviceLocal);
        {
            Kataglyphis::UploadBatch batch(device, pool.get(), 256, &queue);
            ASSERT_EQ(batch.stageBuffer(target.getBuffer(), 256).size(), 256U);
            {
                const ScopedDispatchFault fault(tested.fault, tested.failCall, VK_ERROR_OUT_OF_DEVICE_MEMORY);
                EXPECT_FALSE(batch.finish()) << "the failed fill reported success";
                EXPECT_GE(fault.calls(), tested.failCall) << "the fill never made the failing call";
            }
            EXPECT_TRUE(batch.ticket().point.empty());
        }
        EXPECT_EQ(capture.errorCount(tested.error), 1U) << "the fill's own error path did not run";
        EXPECT_EQ(queue.submitCount() - submits_before, tested.copiesSubmitted ? 1U : 0U)
          << "copies were submitted that no acquire follows, or the submitted ones went uncounted";
        if (!tested.copiesSubmitted) {
            EXPECT_EQ(queue.hostWaitCount(), waits_before) << "the fill waited for copies it never submitted";
        }
        EXPECT_EQ(queue.ringsInFlight(), 0U) << "the failed fill still holds its ring";
    }
    queue.splitSubmitsForTesting(false);
    harness.render_frame();
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The ring is reused within a load: a fill must not write bytes a submitted copy has yet to read.
TEST(Integration, FillsPastTheRingReuseItsBytesOnlyOnceTheirCopiesEnd)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    harness.render_frames(2);
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    constexpr std::size_t kBuffers = 8;
    constexpr vk::DeviceSize kBytes = 4096;
    for (const bool split : { false, true }) {
        Kataglyphis::UploadQueue &queue = harness.renderer->getUploadQueue();
        queue.splitSubmitsForTesting(split);
        std::vector<Kataglyphis::VulkanBuffer> targets(kBuffers);
        const std::uint64_t submits_before = queue.submitCount();
        const std::uint64_t waits_before = queue.hostWaitCount();
        // The queue holds every copy until the host opens this gate, so a ring reused early is overwritten.
        vk::SemaphoreTypeCreateInfo gate_type{ vk::SemaphoreType::eTimeline, 0 };
        vk::SemaphoreCreateInfo gate_info{};
        gate_info.pNext = &gate_type;
        auto [gate_result, gate] = device->getLogicalDevice().createSemaphoreUnique(gate_info);
        ASSERT_EQ(gate_result, vk::Result::eSuccess);
        const vk::SemaphoreSubmitInfo gate_wait{ gate.get(), 1, vk::PipelineStageFlagBits2::eAllCommands };
        vk::SubmitInfo2 gated{};
        gated.waitSemaphoreInfoCount = 1;
        gated.pWaitSemaphoreInfos = &gate_wait;
        ASSERT_EQ(device->getGraphicsQueue().submit2(gated), vk::Result::eSuccess);
        {
            const std::jthread opener([&device, gate = gate.get()] {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                std::ignore = device->getLogicalDevice().signalSemaphore(vk::SemaphoreSignalInfo{ gate, 1 });
            });
            // One buffer per ring, so every fill after the second reuses a ring a copy has read.
            Kataglyphis::UploadBatch batch(device, pool.get(), kBytes, &queue);
            for (std::size_t index = 0; index < kBuffers; ++index) {
                targets[index].create(device,
                  "ring reuse target",
                  kBytes,
                  vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc,
                  vk::MemoryPropertyFlagBits::eDeviceLocal);
                const std::span<std::byte> staged = batch.stageBuffer(targets[index].getBuffer(), kBytes);
                ASSERT_EQ(staged.size(), kBytes);
                std::fill(staged.begin(), staged.end(), static_cast<std::byte>(index + 1U));
            }
            ASSERT_TRUE(batch.finish());
            EXPECT_EQ(queue.submitCount() - submits_before, kBuffers) << "each buffer was to fill a ring of its own";
            EXPECT_GE(queue.hostWaitCount() - waits_before, 1U) << "the third fill took a ring the gate still held";
            batch.ticket().wait();
        }

        Kataglyphis::VulkanBuffer readback;
        readback.create(device,
          "ring reuse readback",
          kBytes * kBuffers,
          vk::BufferUsageFlagBits::eTransferDst,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        ASSERT_NE(readback.getMappedData(), nullptr);
        vk::CommandBuffer commands = Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(
          device->getLogicalDevice(), pool.get());
        ASSERT_TRUE(static_cast<bool>(commands));
        for (std::size_t index = 0; index < kBuffers; ++index) {
            commands.copyBuffer(
              targets[index].getBuffer(), readback.getBuffer(), vk::BufferCopy{ 0, index * kBytes, kBytes });
        }
        ASSERT_TRUE(Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(
          device->getLogicalDevice(), pool.get(), device->getGraphicsQueue(), commands));
        const auto *bytes = static_cast<const unsigned char *>(readback.getMappedData());
        for (std::size_t index = 0; index < kBuffers; ++index) {
            const auto expected = static_cast<unsigned char>(index + 1U);
            const std::size_t wrong = static_cast<std::size_t>(std::count_if(bytes + index * kBytes,
              bytes + (index + 1U) * kBytes,
              [expected](unsigned char b) { return b != expected; }));
            EXPECT_EQ(wrong, 0U) << (split ? "split" : "single") << " submits: buffer " << index
                                 << " holds bytes of another fill";
        }
    }
    harness.renderer->getUploadQueue().splitSubmitsForTesting(false);
}
