// Goldens: a frame draws, its stages run in order, timing, culling, framing and presentation hold, sync stays clean.

#include "ImGuiInputDriver.hpp"
#include "ScopedDispatchFault.hpp"
#include "ScopedLogCapture.hpp"
#include "ScopedTempDir.hpp"
#include "common/Globals.hpp"
#include "common/ResultReturningCalls.hpp"
#include "common/SavedViews.hpp"
#include "renderer/DebugLines.hpp"
#include "renderer/DebugView.hpp"

// Last: it imports the engine.
#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kDefaultBloomStrength;
using Kataglyphis::TestSupport::DispatchFault;
using Kataglyphis::TestSupport::FaultedBuffers;
using Kataglyphis::TestSupport::ScopedDispatchFault;
using Kataglyphis::TestSupport::ScopedLogCapture;
using Kataglyphis::TestSupport::ScopedTempDir;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kDefaultSsaoStrength;
using Kataglyphis::VulkanRendererInternals::FrontendShared::Tonemapper;

namespace {

// An unlit red 2-unit card at x = 100, which the golden view never sees, and a narrow camera ten units in front of it.
std::filesystem::path write_card_camera_model(const std::filesystem::path &dir)
{
    std::filesystem::path model = dir / "card_camera.gltf";
    antfrastructure::temp_files::write_file(model, R"GLTF({
          "asset": { "version": "2.0", "copyright": "Card by Somebody, CC0" },
          "extensionsUsed": [ "KHR_materials_unlit" ],
          "scene": 0,
          "scenes": [ { "nodes": [ 0, 1 ], "extras": { "active_camera": "Front" } } ],
          "nodes": [ { "mesh": 0 }, { "name": "Front", "camera": 0, "translation": [101, 1, 10] } ],
          "cameras": [ { "type": "perspective", "perspective": { "yfov": 0.4, "znear": 0.1 } } ],
          "materials": [ { "doubleSided": true, "extensions": { "KHR_materials_unlit": {} },
                           "pbrMetallicRoughness": { "baseColorFactor": [1, 0, 0, 1] } } ],
          "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "material": 0 } ] } ],
          "accessors": [ { "componentType": 5126, "count": 6, "type": "VEC3",
                           "min": [100, 0, 0], "max": [102, 2, 0], "bufferView": 0 } ],
          "bufferViews": [ { "buffer": 0, "byteLength": 72 } ],
          "buffers": [ { "byteLength": 72, "uri": "data:application/octet-stream;base64,AADIQgAAAAAAAAAAAADMQgAAAAAAAAAAAADMQgAAAEAAAAAAAADIQgAAAAAAAAAAAADMQgAAAEAAAAAAAADIQgAAAEAAAAAA" } ]
        })GLTF");
    return model;
}

// headless_render's --mode names, so a comparison asks both renderers for one frame; false for any other name.
bool use_graded_mode(EngineHarness &harness, const std::string &mode)
{
    GUIRendererSharedVars &renderer_vars = harness.useForwardRaster();
    if (mode == "forward") { return true; }
    if (mode == "deferred") {
        renderer_vars.rasterizationMode = RasterizationMode::Deferred;
        return true;
    }
    if (mode == "raytraced") {
        renderer_vars.raytracing = true;
        return true;
    }
    if (mode == "pathtraced") {
        renderer_vars.pathTracing = true;
        return true;
    }
    return false;
}

// KATAGLYPHIS_FRAME_VIEW=FILE#NAME, the comparison scripts' --view: its camera and sun, in the test's own mode.
void take_frame_view(EngineHarness &harness)
{
    const std::string address = antfrastructure::environment::variable("KATAGLYPHIS_FRAME_VIEW").value_or("");
    if (address.empty()) { return; }
    Kataglyphis::LoadedView loaded = Kataglyphis::loadView(address);
    ASSERT_TRUE(loaded.view.has_value()) << "KATAGLYPHIS_FRAME_VIEW: " << loaded.problem;
    loaded.view->mode.reset();
    harness.renderer->startAtView(std::move(*loaded.view));
}

// Every graded path-traced frame is the mean of this many samples, compare-renderer-pixels.sh's --samples.
constexpr int GRADED_SAMPLES = 64;

bool is_card_red(const std::uint8_t *pixel) { return pixel[0] > 2 * pixel[1] + 40 && pixel[0] > 2 * pixel[2] + 40; }

using Kataglyphis::VulkanRendererInternals::DebugView;

// A display colour in codes.
using Code = std::array<int, 3>;
// debug_view.slang's DEBUG_WIRE_FACE; its DEBUG_WIRE_EDGE is mostly green.
constexpr Code kWireFace = { 32, 32, 32 };
// Rounding on the way through an 8-bit G-buffer target and the encode.
constexpr int kCodeRounding = 1;
constexpr std::array kRasterPaths = { RasterizationMode::Forward, RasterizationMode::Deferred };

const char *path_name(RasterizationMode path) { return path == RasterizationMode::Forward ? "forward" : "deferred"; }

// A material whose every value differs from the others, so no debug view passes with a neighbour's.
nlohmann::json told_apart_material(double alpha = 1.0)
{
    nlohmann::json material;
    material["pbrMetallicRoughness"]["baseColorFactor"] = { 0.25, 0.5, 0.75, alpha };
    material["pbrMetallicRoughness"]["metallicFactor"] = 0.25;
    material["pbrMetallicRoughness"]["roughnessFactor"] = 0.5;
    // Emits (0.125, 0, 4).
    material["emissiveFactor"] = { 0.03125, 0.0, 1.0 };
    material["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] = 4.0;
    // A quarter of a black map.
    material["occlusionTexture"]["index"] = 0;
    material["occlusionTexture"]["strength"] = 0.25;
    // 0.04 of a plain dielectric, tinted to (0.04, 0.25, 1).
    material["extensions"]["KHR_materials_specular"]["specularColorFactor"] = { 1.0, 6.25, 25.0 };
    if (alpha < 1.0) { material["alphaMode"] = "BLEND"; }
    return material;
}

std::optional<GltfVariant> write_debug_cards(const char *file_name,
  const std::vector<nlohmann::json> &materials,
  const std::vector<std::pair<size_t, nlohmann::json>> &nodes)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&](nlohmann::json &gltf) {
        make_card_scene(gltf, materials, nodes);
        gltf["images"] = nlohmann::json::array({ { { "uri", ZERO_ROUGHNESS_PNG } } });
        gltf["textures"] = nlohmann::json::array({ { { "source", 0 } } });
        gltf["extensionsUsed"] = { "KHR_materials_unlit", "KHR_materials_emissive_strength", "KHR_materials_specular" };
    });
}

// A card that faces the camera of look_from_the_front, `side` wide and high.
nlohmann::json facing_card(const glm::vec3 &centre, float side)
{ return card_node(centre, glm::vec3(side, 0.0F, 0.0F), glm::vec3(0.0F, side, 0.0F)); }

// Four units before the origin, whose card of side 1 is then 232 pixels wide.
void look_from_the_front(EngineHarness &harness)
{
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 4.0F));
    harness.camera->set_orientation(-90.0F, 0.0F);
}

// A frame and the matrix that says which of its pixels shows a point.
struct PlacedFrame
{
    std::vector<uint8_t> rgba;
    uint32_t width = 0;
    uint32_t height = 0;
    glm::mat4 view_projection{ 1.0F };

    [[nodiscard]] Code at(uint32_t x, uint32_t y) const
    {
        const size_t base = (static_cast<size_t>(y) * width + x) * 4U;
        return { rgba[base], rgba[base + 1U], rgba[base + 2U] };
    }
    [[nodiscard]] glm::uvec2 pixel_of(const glm::vec3 &point) const
    {
        const glm::vec4 clip = view_projection * glm::vec4(point, 1.0F);
        const glm::vec2 share = (glm::vec2(clip) / clip.w) * 0.5F + 0.5F;
        return { static_cast<uint32_t>(share.x * static_cast<float>(width)),
            static_cast<uint32_t>(share.y * static_cast<float>(height)) };
    }
    [[nodiscard]] Code at(const glm::vec3 &point) const
    {
        const glm::uvec2 pixel = pixel_of(point);
        return at(pixel.x, pixel.y);
    }
    // Whether the pixel that shows `point`, or one next to it, holds an edge; multisampling may mix it with a face.
    [[nodiscard]] bool has_edge(const glm::vec3 &point) const
    {
        const glm::uvec2 pixel = pixel_of(point);
        for (uint32_t y = pixel.y - 1U; y <= pixel.y + 1U; ++y) {
            for (uint32_t x = pixel.x - 1U; x <= pixel.x + 1U; ++x) {
                if (is_edge(at(x, y))) { return true; }
            }
        }
        return false;
    }
    static bool is_edge(const Code &shown) { return shown[1] > 120 && shown[1] > shown[0] && shown[2] > shown[0]; }
};

PlacedFrame placed_frame(EngineHarness &harness, DebugView view, RasterizationMode path)
{
    harness.settings.renderer.debug_view = view;
    harness.settings.renderer.rasterizationMode = path;
    PlacedFrame frame;
    frame.rgba = harness.capture_frame(frame.width, frame.height);
    frame.view_projection = harness_view_projection(harness, frame.width, frame.height);
    return frame;
}

int apart(const Code &a, const Code &b)
{ return std::max({ std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2]) }); }

std::string text_of(const Code &code)
{ return "(" + std::to_string(code[0]) + ", " + std::to_string(code[1]) + ", " + std::to_string(code[2]) + ")"; }

const std::string &label_of(DebugView view) { return Kataglyphis::VulkanRendererInternals::debugViewRow(view).label; }

using Kataglyphis::VulkanRendererInternals::DebugLineSet;

// The colours of render_core's debug_lines.rs, as light.
constexpr glm::vec3 kSceneBoxLine(1.0F);
constexpr glm::vec3 kMeshBoxLine(0.05F, 0.6F, 1.0F);
constexpr glm::vec3 kLightLine(1.0F, 0.45F, 0.02F);
constexpr glm::vec3 kCullingLine(1.0F, 0.05F, 0.8F);
// Of the cards under the lines, and what a line behind one leaves of it: debug_lines.slang's LINE_BEHIND.
constexpr float kLineGround = 0.1F;
constexpr float kLineBehind = 0.2F;
// The half-float target and the encode.
constexpr int kLineRounding = 2;

glm::vec3 behind_a_card(const glm::vec3 &light)
{ return kLineBehind * light + glm::vec3((1.0F - kLineBehind) * kLineGround); }

// The display's code of `light`.
Code code_of(const glm::vec3 &light)
{
    Code code{};
    for (int c = 0; c < 3; ++c) {
        const float encoded =
          light[c] <= 0.0031308F ? 12.92F * light[c] : 1.055F * std::pow(light[c], 1.0F / 2.4F) - 0.055F;
        code[static_cast<size_t>(c)] = static_cast<int>(std::lround(encoded * 255.0F));
    }
    return code;
}

nlohmann::json line_ground_material()
{
    nlohmann::json material;
    material["pbrMetallicRoughness"]["baseColorFactor"] = { kLineGround, kLineGround, kLineGround, 1.0 };
    material["doubleSided"] = true;
    return material;
}

// The card of the box tests: its box stands half a card out before and behind it.
nlohmann::json slanted_card()
{
    const float half = std::sqrt(0.5F);
    return card_node(glm::vec3(0.0F), glm::vec3(half, 0.0F, -half), glm::vec3(0.0F, 1.0F, 0.0F));
}
constexpr float kSlantedReach = 0.35355F;

// The surfaces' plain colour, so that a line has a code of its own.
PlacedFrame line_frame(EngineHarness &harness, std::initializer_list<DebugLineSet> sets, RasterizationMode path)
{
    harness.settings.renderer.debug_lines = 0;
    for (const DebugLineSet set : sets) {
        harness.settings.renderer.debug_lines =
          Kataglyphis::VulkanRendererInternals::withLines(harness.settings.renderer.debug_lines, set, true);
    }
    return placed_frame(harness, harness.settings.renderer.debug_view, path);
}

// Whether `point` lies in the picture, two pixels or more from its edge.
bool shows_point(const PlacedFrame &frame, const glm::vec3 &point)
{
    const glm::vec4 clip = frame.view_projection * glm::vec4(point, 1.0F);
    if (clip.w <= 0.0F || clip.z < 0.0F || clip.z > clip.w) { return false; }
    const glm::vec2 at = ((glm::vec2(clip) / clip.w) * 0.5F + 0.5F) * glm::vec2(frame.width, frame.height);
    return at.x >= 2.0F && at.y >= 2.0F && at.x < static_cast<float>(frame.width) - 2.0F
           && at.y < static_cast<float>(frame.height) - 2.0F;
}

// The colours within a pixel of the one that shows `point`.
std::vector<Code> codes_near(const PlacedFrame &frame, const glm::vec3 &point)
{
    const glm::uvec2 pixel = frame.pixel_of(point);
    std::vector<Code> codes;
    for (uint32_t y = pixel.y - 1U; y <= pixel.y + 1U; ++y) {
        for (uint32_t x = pixel.x - 1U; x <= pixel.x + 1U; ++x) { codes.push_back(frame.at(x, y)); }
    }
    return codes;
}

bool has_line(const PlacedFrame &frame, const glm::vec3 &point, const glm::vec3 &light)
{
    const Code wanted = code_of(light);
    const std::vector<Code> codes = codes_near(frame, point);
    return std::ranges::any_of(codes, [&](const Code &shown) { return apart(shown, wanted) <= kLineRounding; });
}

}// namespace

// Cheapest guard against the whole render graph silently producing nothing.
TEST(GoldenRender, RendersNonBlankFrame)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    const std::string mode =
      antfrastructure::environment::variable("KATAGLYPHIS_GRADED_FRAME_MODE").value_or("forward");
    ASSERT_TRUE(use_graded_mode(harness, mode)) << "KATAGLYPHIS_GRADED_FRAME_MODE names no mode: " << mode;
    auto &renderer_vars = harness.settings.renderer;
    if ((renderer_vars.raytracing || renderer_vars.pathTracing) && !harness.renderer->tracesRays()) {
        GTEST_SKIP() << "Hardware raytracing unsupported; no " << mode << " frame.";
    }
    harness.settings.scene.shadows_enabled = true;
    ASSERT_NO_FATAL_FAILURE(take_frame_view(harness));

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    if (renderer_vars.pathTracing) {
        // The captured frame adds the last samples, so the mean holds exactly GRADED_SAMPLES.
        const int per_frame = renderer_vars.pathTracingSamplesPerPixel;
        renderer_vars.pathTracingRestartRequested = true;
        harness.render_frame();
        harness.render_frames(GRADED_SAMPLES / per_frame - 2);
    }

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    if (renderer_vars.pathTracing) {
        EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, static_cast<uint64_t>(GRADED_SAMPLES));
    }

    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_FALSE(frame.empty()) << "Frame capture returned no pixels.";
    EXPECT_GT(width, 0U);
    EXPECT_GT(height, 0U);
    ASSERT_EQ(frame.size(), static_cast<size_t>(width) * static_cast<size_t>(height) * 4U)
      << "Captured buffer size does not match the reported extent.";

    // The renderer comparisons grade this very frame beside the Rust renderer's (gpu-golden-testing.md).
    if (const auto png = antfrastructure::environment::variable("KATAGLYPHIS_GRADED_FRAME_PNG"); png && !png->empty()) {
        EXPECT_NE(stbi_write_png(png->c_str(),
                    static_cast<int>(width),
                    static_cast<int>(height),
                    4,
                    frame.data(),
                    static_cast<int>(width) * 4),
          0)
          << "Failed to write " << *png;
    }

    const FrameStructure structure = frame_structure(frame);
    EXPECT_GT(structure.stddev, kFrameMinStddev)
      << "Frame is essentially uniform (luminance stddev " << structure.stddev
      << "); the render graph likely produced a blank image.";
    EXPECT_GT(structure.lit_fraction, kFrameMinLitFraction)
      << "Only " << (structure.lit_fraction * 100.0) << "% of pixels are non-black; the frame looks empty.";
    EXPECT_GT(structure.buckets, kFrameMinBuckets)
      << "Only " << structure.buckets << " distinct luminance levels present; the frame looks like a flat fill.";
}

// The post-chain budget workload (gpu-timing-budgets.json): RendersNonBlankFrame with the chain at its defaults.
TEST(GoldenRender, RendersNonBlankFrameThroughThePostChain)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.settings.scene.shadows_enabled = true;
    auto &renderer_vars = harness.settings.renderer;
    // The defaults the harness pins away; auto exposure is off by default, and the budget measures its histogram.
    const GUIRendererSharedVars defaults{};
    renderer_vars.auto_exposure = true;
    renderer_vars.bloom_strength = kDefaultBloomStrength;
    renderer_vars.ssao_strength = kDefaultSsaoStrength;
    renderer_vars.dither = defaults.dither;
    renderer_vars.exposure_ev = defaults.exposure_ev;

    // The app's clock moves, so the exposure adapts as it would on screen; the dump counts frames of Dinosaurs only.
    harness.wait_for_model();
    for (int frame = 0; frame < WARMUP_FRAMES; ++frame) {
        harness.settings.time_seconds += 0.1;
        harness.render_frame();
    }
    harness.wait_for_model();
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "shadow_cascades", "main", "histogram", "exposure_reduce", "bloom", "post" }))
      << "the workload does not run the whole post chain";

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
    ASSERT_EQ(frame.size(), static_cast<size_t>(width) * static_cast<size_t>(height) * 4U)
      << "Captured buffer size does not match the reported extent.";

    const FrameStructure structure = frame_structure(frame);
    EXPECT_GT(structure.stddev, kFrameMinStddev) << "Frame is essentially uniform (stddev " << structure.stddev << ")";
    EXPECT_GT(structure.lit_fraction, kFrameMinLitFraction)
      << "Only " << (structure.lit_fraction * 100.0) << "% of pixels are non-black";
    EXPECT_GT(structure.buckets, kFrameMinBuckets) << "Only " << structure.buckets << " distinct luminance levels";

    // SSAO records inside main, so only its timing shows that it ran; a slice is read an image's lap later.
    if (harness.feedback.gpuTimings.supported) {
        for (uint32_t lap = 0; lap <= harness.renderer->swapChainImageCount(); ++lap) {
            harness.settings.time_seconds += 0.1;
            harness.render_frame();
        }
        for (const GpuTimedPass pass : { GpuTimedPass::Ssao, GpuTimedPass::Histogram, GpuTimedPass::Bloom }) {
            EXPECT_GE(harness.feedback.gpuTimings.pass_ms[static_cast<std::size_t>(pass)], 0.0F)
              << "pass " << static_cast<int>(pass) << " was never timed";
        }
    }
}

// The registry replaced a hard-wired record_commands; a frame must still record the passes in its old order.
TEST(GoldenRender, BuiltInStagesRecordInTheFrameOrder)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();
    scene_vars.shadows_enabled = true;
    scene_vars.clouds_enabled = true;
    // The first clouded frame bakes their shadow before main lights by it; the upsample follows the half march.
    harness.render_frames(1);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{
        "shadow_cascades", "cloud_shadow", "main", "clouds", "cloud_upsample", "exposure_reduce", "post" }));

    // A full-resolution march fills the full-size target itself; still clouds under a still sun keep their bake.
    scene_vars.cloud_half_resolution = false;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "shadow_cascades", "main", "clouds", "exposure_reduce", "post" }));

    // A turned sun rebakes; with Cloud shadows off nothing bakes, however the sun turns.
    scene_vars.directional_light_direction[0] = -scene_vars.directional_light_direction[0];
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "shadow_cascades", "cloud_shadow", "main", "clouds", "exposure_reduce", "post" }));
    scene_vars.cloud_shadows = false;
    scene_vars.directional_light_direction[0] = -scene_vars.directional_light_direction[0];
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "shadow_cascades", "main", "clouds", "exposure_reduce", "post" }));

    scene_vars.shadows_enabled = false;
    scene_vars.clouds_enabled = false;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "main", "exposure_reduce", "post" }));

    // Auto exposure meters the HDR target before the reduce.
    harness.settings.renderer.auto_exposure = true;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "main", "histogram", "exposure_reduce", "post" }));

    // Bloom thresholds the exposed frame, so it follows the reduce; post adds it.
    harness.settings.renderer.bloom_strength = 0.6F;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "main", "histogram", "exposure_reduce", "bloom", "post" }));

    // The fog's volume fills from the shadow maps, so it follows both; without a shadow there is none to fill.
    harness.settings.renderer.bloom_strength = 0.0F;
    harness.settings.renderer.auto_exposure = false;
    scene_vars.fog_enabled = true;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "main", "exposure_reduce", "post" }));
    scene_vars.shadows_enabled = true;
    scene_vars.clouds_enabled = true;
    scene_vars.cloud_shadows = true;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{
        "shadow_cascades", "cloud_shadow", "fog_volume", "main", "clouds", "exposure_reduce", "post" }));
    // The clouds' shadow alone fills it too.
    scene_vars.shadows_enabled = false;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "fog_volume", "main", "clouds", "exposure_reduce", "post" }));
    scene_vars.fog_enabled = false;
    harness.settings.renderer.bloom_strength = 0.6F;
    harness.settings.renderer.auto_exposure = true;

    // The temporal mean takes the clouds in before anything meters or thresholds the picture; FXAA would only blur it.
    harness.settings.renderer.temporal_aa = true;
    harness.settings.renderer.fxaaMode = FxaaMode::Always;
    scene_vars.clouds_enabled = true;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "main", "clouds", "temporal", "histogram", "exposure_reduce", "bloom", "post" }));
    harness.settings.renderer.temporal_aa = false;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->renderStageRegistry().lastRecorded(),
      (std::vector<std::string>{ "main", "clouds", "histogram", "exposure_reduce", "bloom", "post", "fxaa" }));
}

// What the registry is for: a pass added from outside VulkanRenderer records, resizes and leaves again.
TEST(GoldenRender, StageAddedFromOutsideTheRendererDrawsAfterPost)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);

    int resizes = 0;
    vk::Extent2D resized_to{};
    Kataglyphis::RenderStage overlay;
    overlay.name = "test_overlay";
    overlay.order = Kataglyphis::RenderStageOrder::Post + 50;
    // Clears the output post left behind to magenta, then hands it back in the layout post left it in.
    overlay.record = [](const Kataglyphis::RenderStageFrame &frame) {
        Kataglyphis::recordImageBarrier(frame.commandBuffer,
          Kataglyphis::buildImageMemoryBarrier(frame.outputImage,
            frame.outputLayout,
            vk::ImageLayout::eColorAttachmentOptimal,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite));
        const std::array<vk::RenderingAttachmentInfo, 1> colour = { Kataglyphis::buildRenderingAttachmentInfo(
          frame.outputImageView,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::AttachmentLoadOp::eClear,
          vk::AttachmentStoreOp::eStore,
          vk::ClearValue{ vk::ClearColorValue{ std::array{ 1.0F, 0.0F, 1.0F, 1.0F } } }) };
        frame.commandBuffer.beginRendering(Kataglyphis::buildRenderingInfo(frame.outputExtent, colour, nullptr));
        frame.commandBuffer.endRendering();
        Kataglyphis::recordImageBarrier(frame.commandBuffer,
          Kataglyphis::buildImageMemoryBarrier(frame.outputImage,
            vk::ImageLayout::eColorAttachmentOptimal,
            frame.outputLayout,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eNone));
    };
    overlay.resize = [&resizes, &resized_to](const Kataglyphis::RenderStageResize &resize) {
        ++resizes;
        resized_to = resize.outputExtent;
    };
    ASSERT_EQ(harness.renderer->addRenderStage(std::move(overlay)), Kataglyphis::RenderStageRegistry::AddResult::Added);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> covered = harness.capture_frame(width, height);
    ASSERT_FALSE(covered.empty()) << "Frame capture returned no pixels.";
    const std::vector<std::string> &recorded = harness.renderer->renderStageRegistry().lastRecorded();
    ASSERT_GE(recorded.size(), 2U);
    EXPECT_EQ(recorded[recorded.size() - 2U], "post");
    EXPECT_EQ(recorded.back(), "test_overlay");

    size_t magenta = 0;
    for (size_t pixel = 0; pixel < covered.size() / 4U; ++pixel) {
        const uint8_t *rgba = &covered[pixel * 4U];
        if (rgba[0] >= 253U && rgba[1] <= 2U && rgba[2] >= 253U) { ++magenta; }
    }
    EXPECT_EQ(magenta, covered.size() / 4U) << "the added stage's clear did not cover the frame post drew";

    harness.renderer->recreateSwapChain();
    EXPECT_EQ(resizes, 1);
    EXPECT_EQ(resized_to, (vk::Extent2D{ width, height }));

    ASSERT_TRUE(harness.renderer->removeRenderStage("test_overlay"));
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> scene = harness.capture_frame(width, height);
    EXPECT_GT(luminance_stddev(scene), 2.0) << "the scene did not come back once the stage was removed";
    EXPECT_EQ(validation.errorCount(), 0) << "the added stage's frames raised validation errors";
}

// Disabled: writes PNGs and asserts nothing; see docs/source/golden-tests-writing.md § Writing a new golden test.
TEST(GoldenRender, DISABLED_DumpsFrameToPng)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    // A screenshot of the editor itself, for looking at the GUI; the pixel comparisons below then differ.
    if (antfrastructure::environment::flag("KATAGLYPHIS_FRAME_DUMP_WITH_UI")) { harness.gui->setOverlayVisible(true); }
    harness.settings.scene.shadows_enabled = true;
    // Must match ShadowsDarkenSomePixels' configuration, or the two cannot be compared.
    harness.settings.scene.cascaded_shadow_intensity = 1.0F;
    ASSERT_NO_FATAL_FAILURE(take_frame_view(harness));

    harness.render_frames(WARMUP_FRAMES);
    harness.render_frames(SETTLE_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    ASSERT_FALSE(frame.empty()) << "Capture returned no pixels.";

    const std::string base = antfrastructure::environment::variable("KATAGLYPHIS_FRAME_DUMP").value_or("frame-dump");
    const auto write = [&](const std::string &suffix, const std::vector<uint8_t> &pixels) {
        const std::string path = base + suffix + ".png";
        ASSERT_NE(stbi_write_png(path.c_str(),
                    static_cast<int>(width),
                    static_cast<int>(height),
                    4,
                    pixels.data(),
                    static_cast<int>(width) * 4),
          0)
          << "Failed to write " << path;
        std::cout << "[  INFO ] wrote " << path << " (" << width << "x" << height << ")\n";
    };

    write("-shadows-on", frame);

    // ShadowsDarkenSomePixels' exact sequence, with the PNG of the very bytes each mean was taken over.
    auto &scene_vars = harness.settings.scene;

    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> golden_order_off = harness.capture_frame(width, height);

    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> golden_order_noise = harness.capture_frame(width, height);

    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> golden_order_on = harness.capture_frame(width, height);

    ASSERT_EQ(golden_order_off.size(), golden_order_on.size());
    GTEST_LOG_(INFO) << "golden-order means: intensity 0.0 = " << mean_luminance(golden_order_off)
                     << ", noise reference (same 0.0 state) = " << mean_luminance(golden_order_noise)
                     << ", intensity 1.0 = " << mean_luminance(golden_order_on);

    write("-golden-order-off", golden_order_off);
    write("-golden-order-on", golden_order_on);

    // One PCF tap makes the term binary, separating a lacy occluder's weak shadow from a defect.
    const int restore_pcf = scene_vars.pcf_radius;
    scene_vars.pcf_radius = 0;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> single_tap_on = harness.capture_frame(width, height);
    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> single_tap_off = harness.capture_frame(width, height);
    scene_vars.pcf_radius = restore_pcf;
    scene_vars.cascaded_shadow_intensity = 1.0F;

    GTEST_LOG_(INFO) << "single-tap PCF means: intensity 1.0 = " << mean_luminance(single_tap_on)
                     << ", intensity 0.0 = " << mean_luminance(single_tap_off);
    write("-singletap-on", single_tap_on);

    std::vector<uint8_t> single_tap_delta(single_tap_on.size(), 255);
    for (size_t i = 0; i + 3 < single_tap_on.size(); i += 4) {
        for (size_t channel = 0; channel < 3; ++channel) {
            const int d = static_cast<int>(single_tap_off[i + channel]) - static_cast<int>(single_tap_on[i + channel]);
            single_tap_delta[i + channel] = static_cast<uint8_t>(255 - std::clamp(d * 4, 0, 255));
        }
    }
    write("-singletap-delta", single_tap_delta);

    // A settle far past SETTLE_FRAMES rules out slow GUI-to-UBO propagation.
    scene_vars.cascaded_shadow_intensity = 0.0F;
    harness.render_frames(20);
    uint32_t off_width = 0;
    uint32_t off_height = 0;
    const std::vector<uint8_t> unshadowed = harness.capture_frame(off_width, off_height);
    ASSERT_EQ(unshadowed.size(), frame.size());

    GTEST_LOG_(INFO) << "dump-order means: intensity 1.0 (first capture) = " << mean_luminance(frame)
                     << ", intensity 0.0 (after 20 frames) = " << mean_luminance(unshadowed);

    write("-shadows-off", unshadowed);

    std::vector<uint8_t> difference(frame.size(), 255);
    for (size_t i = 0; i + 3 < frame.size(); i += 4) {
        for (size_t channel = 0; channel < 3; ++channel) {
            const int delta = static_cast<int>(unshadowed[i + channel]) - static_cast<int>(frame[i + channel]);
            // Inverted 32x gain, because this scene's shadow is genuinely faint.
            difference[i + channel] = static_cast<uint8_t>(255 - std::clamp(delta * 32, 0, 255));
        }
    }
    write("-shadow-delta", difference);

    // Delta of the golden-order pair too, at the same gain.
    std::vector<uint8_t> golden_delta(golden_order_on.size(), 255);
    for (size_t i = 0; i + 3 < golden_order_on.size(); i += 4) {
        for (size_t channel = 0; channel < 3; ++channel) {
            const int d =
              static_cast<int>(golden_order_off[i + channel]) - static_cast<int>(golden_order_on[i + channel]);
            golden_delta[i + channel] = static_cast<uint8_t>(255 - std::clamp(d * 32, 0, 255));
        }
    }
    write("-golden-order-delta", golden_delta);
}

// Mean row of the pixels at x >= 68% where `after` moves any channel more than 12 levels from `before`.
static std::optional<double> changed_centroid_row(const std::vector<uint8_t> &before,
  const std::vector<uint8_t> &after,
  uint32_t w,
  uint32_t h,
  size_t &count)
{
    double row_sum = 0.0;
    count = 0;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = (w * 68U) / 100U; x < w; ++x) {
            const size_t base = (static_cast<size_t>(y) * w + x) * 4U;
            for (size_t c = 0; c < 3U; ++c) {
                if (std::abs(static_cast<int>(after[base + c]) - static_cast<int>(before[base + c])) > 12) {
                    row_sum += static_cast<double>(y);
                    ++count;
                    break;
                }
            }
        }
    }
    return count > 200U ? std::optional<double>(row_sum / static_cast<double>(count)) : std::nullopt;
}

// The camera aims at y = 4 where the red/green cards stand: y = 6.5 belongs in the upper half, 1.5 in the lower.
TEST(GoldenRender, WorldUpIsScreenUp)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    struct Mode
    {
        const char *name;
        bool raytracing;
        RasterizationMode raster;
    };
    std::vector<Mode> modes{ { "forward", false, RasterizationMode::Forward },
        { "deferred", false, RasterizationMode::Deferred } };
    if (harness.renderer->tracesRays()) { modes.push_back({ "raytracing", true, RasterizationMode::Forward }); }

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";
    // A card's shadow on the ground would pull its changed-pixel centroid down.
    harness.settings.scene.shadows_enabled = false;

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture_all = [&] {
        std::vector<std::vector<uint8_t>> frames;
        for (const Mode &mode : modes) {
            auto &renderer_vars = harness.settings.renderer;
            renderer_vars.raytracing = mode.raytracing;
            renderer_vars.pathTracing = false;
            renderer_vars.rasterizationMode = mode.raster;
            harness.render_frames(SETTLE_FRAMES);
            frames.push_back(harness.capture_frame(width, height));
        }
        return frames;
    };
    const auto add_card = [&](float y) {
        const glm::mat4 placement =
          glm::translate(glm::mat4(1.0F), glm::vec3(5.0F, y, 15.0F)) * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
        return harness.renderer->addModel(TWO_PRIMITIVE_MODEL, placement).has_value();
    };

    const auto base = capture_all();
    ASSERT_TRUE(add_card(6.5F)) << "adding the high card failed";
    const auto high = capture_all();
    ASSERT_TRUE(add_card(1.5F)) << "adding the low card failed";
    const auto low = capture_all();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    const double half = static_cast<double>(height) / 2.0;
    for (size_t i = 0; i < modes.size(); ++i) {
        ASSERT_FALSE(base[i].empty() || high[i].empty() || low[i].empty()) << modes[i].name;
        size_t high_count = 0;
        size_t low_count = 0;
        const auto high_row = changed_centroid_row(base[i], high[i], width, height, high_count);
        const auto low_row = changed_centroid_row(high[i], low[i], width, height, low_count);
        GTEST_LOG_(INFO) << modes[i].name << ": high card " << high_count << " px at mean row "
                         << high_row.value_or(-1.0) << ", low card " << low_count << " px at mean row "
                         << low_row.value_or(-1.0) << " of " << height;
        ASSERT_TRUE(high_row.has_value() && low_row.has_value())
          << modes[i].name << ": a card did not brighten the right of the frame - framing changed";
        EXPECT_LT(*high_row, half) << modes[i].name << ": the card above the aim point is in the lower half";
        EXPECT_GT(*low_row, half) << modes[i].name << ": the card below the aim point is in the upper half";
    }
}

// Culling that works has no visual signature, so the wiring is checked through drawn/considered counters.
TEST(GoldenRender, FrustumCullingDropsOffscreenMeshesOnly)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.frustum_culling_enabled = true;

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // The default debug camera frames the scene, so everything is visible.
    const unsigned int considered = harness.feedback.visibility.meshes_total;
    ASSERT_GT(considered, 0U) << "the renderer reported considering no meshes at all; "
                                 "the visibility counters are not being written";
    EXPECT_EQ(harness.feedback.visibility.meshes_drawn, considered)
      << "culling dropped geometry the camera is looking straight at";

    // Far past the far plane, with the scene behind the camera.
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 5000.0F));
    harness.render_frames(SETTLE_FRAMES);

    EXPECT_EQ(harness.feedback.visibility.meshes_total, considered)
      << "the number of meshes considered must not change when the camera moves";
    EXPECT_EQ(harness.feedback.visibility.meshes_drawn, 0U)
      << "a scene entirely outside the view should be culled completely, but "
      << harness.feedback.visibility.meshes_drawn << " mesh(es) were still drawn";

    // Separates "culling works" from "the renderer stopped drawing".
    renderer_vars.frustum_culling_enabled = false;
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_EQ(harness.feedback.visibility.meshes_drawn, considered)
      << "with culling disabled every mesh must be submitted regardless of the camera";

    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

// Covers the whole loop: env var, accumulation over real frames, the write in cleanUp, and the schema.
TEST(GoldenRender, GpuTimingJsonDumpIsWrittenAndSane)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("gpu-timing");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path json_path = dir.path() / "dump.json";
    // The renderer reads it in cleanUp, so it must outlive the harness.
    const ScopedEnvVar scoped_path("KATAGLYPHIS_GPU_TIMING_JSON", json_path.string());
    constexpr int LOADED_FRAMES = 30;

    {
        EngineHarness harness;
        harness.useForwardRaster();
        harness.settings.scene.shadows_enabled = true;

        // Fresh query pools are unreadable until recorded once, so the first readbacks measure nothing.
        harness.render_frames(LOADED_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while rendering.";
    }// the renderer's destructor writes the dump

    std::ifstream file(json_path);
    ASSERT_TRUE(file.is_open()) << "Renderer teardown did not write " << json_path;
    std::stringstream content;
    content << file.rdbuf();

    // Non-throwing parse: exceptions are disabled project-wide.
    const nlohmann::json dump = nlohmann::json::parse(content.str(), nullptr, false);
    ASSERT_FALSE(dump.is_discarded()) << "GPU timing dump is not valid JSON: " << content.str();

    ASSERT_TRUE(dump.contains("frames_measured")) << dump.dump(2);
    ASSERT_TRUE(dump.contains("timestamps_supported")) << dump.dump(2);
    ASSERT_TRUE(dump.contains("passes")) << dump.dump(2);
    ASSERT_TRUE(dump["passes"].is_object()) << dump.dump(2);

    if (!dump["timestamps_supported"].get<bool>()) {
        // A parsing file is what separates "cannot measure" from "export broken" here.
        EXPECT_EQ(dump["frames_measured"].get<std::uint64_t>(), 0U)
          << "A device without timestamps cannot have measured frames.";
        EXPECT_TRUE(dump["passes"].empty()) << dump.dump(2);
        GTEST_SKIP() << "GPU timestamps unsupported on this device; average checks not possible.";
    }

    EXPECT_GT(dump["frames_measured"].get<std::uint64_t>(), 0U)
      << "Timestamps are supported but no frame produced a valid sample: " << dump.dump(2);
    // About 240 sky-only frames before Dinosaurs arrived once outweighed its six, so Forward read 60 times too cheap.
    EXPECT_LE(dump["frames_measured"].get<std::uint64_t>(), static_cast<std::uint64_t>(LOADED_FRAMES))
      << "the dump counted frames drawn before the model arrived, or the load frame: " << dump.dump(2);

    // These are bracketed every frame, so absence means broken accumulation, not a disabled feature.
    for (const char *always_recorded : { "Main", "Forward", "Post" }) {
        EXPECT_TRUE(dump["passes"].contains(always_recorded))
          << "Pass '" << always_recorded << "' is recorded every frame but missing: " << dump.dump(2);
    }
    // The sky draws inside Forward, as Rust's does, so no scope of its own times it.
    EXPECT_FALSE(dump["passes"].contains("Sky")) << dump.dump(2);
    // A forward frame draws inside Main through Forward alone; the budget script sums only what nests nowhere.
    ASSERT_TRUE(dump.contains("nested_in") && dump["nested_in"].is_object()) << dump.dump(2);
    EXPECT_EQ(dump["nested_in"].value("Forward", ""), "Main") << dump.dump(2);
    for (const char *not_drawn : { "GBuffer", "DeferredLighting" }) {
        EXPECT_FALSE(dump["passes"].contains(not_drawn)) << "a forward run timed " << not_drawn << ": " << dump.dump(2);
    }
    if (dump["passes"].contains("Main") && dump["passes"].contains("Forward")) {
        EXPECT_LE(dump["passes"]["Forward"].get<double>(), dump["passes"]["Main"].get<double>() * 1.01)
          << "Forward is stamped inside Main, so it cannot take longer: " << dump.dump(2);
    }

    for (const auto &[pass_name, average_ms] : dump["passes"].items()) {
        ASSERT_TRUE(average_ms.is_number()) << "Pass '" << pass_name << "' is not a number: " << dump.dump(2);
        const double value = average_ms.get<double>();
        EXPECT_TRUE(std::isfinite(value)) << "Pass '" << pass_name << "' average is not finite.";
        EXPECT_GE(value, 0.0) << "Pass '" << pass_name << "' average is negative.";
    }
}

// Main times the scope that drew inside it: Forward, or the deferred pair stamped around the G-buffer pass.
TEST(GoldenRender, GpuTimingSplitsMainIntoTheScopeThatDrew)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    const auto &timings = harness.feedback.gpuTimings;
    auto &renderer_vars = harness.useForwardRaster();
    // A frame reads back what its swapchain image drew last, so past the image count every reading is this mode's.
    constexpr int READBACK_FRAMES = 8;
    harness.render_frames(WARMUP_FRAMES + READBACK_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    if (!timings.supported) { GTEST_SKIP() << "GPU timestamps unsupported on this device."; }

    const auto ms = [&timings](GpuTimedPass pass) { return timings.pass_ms[static_cast<size_t>(pass)]; };
    EXPECT_GE(ms(GpuTimedPass::Main), 0.0F);
    EXPECT_GE(ms(GpuTimedPass::Forward), 0.0F) << "a forward frame must time Forward";
    const float forward_ms = ms(GpuTimedPass::Forward);
    EXPECT_LT(ms(GpuTimedPass::GBuffer), 0.0F) << "a forward frame timed a G-buffer pass";
    EXPECT_LT(ms(GpuTimedPass::DeferredLighting), 0.0F) << "a forward frame timed a lighting pass";

    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    harness.render_frames(READBACK_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_GE(ms(GpuTimedPass::Main), 0.0F);
    EXPECT_GE(ms(GpuTimedPass::GBuffer), 0.0F) << "a deferred frame must time its G-buffer pass";
    EXPECT_GE(ms(GpuTimedPass::DeferredLighting), 0.0F) << "a deferred frame must time its lighting pass";
    EXPECT_LT(ms(GpuTimedPass::Forward), 0.0F) << "a deferred frame timed Forward";
    EXPECT_LT(ms(GpuTimedPass::RayTrace), 0.0F);
    EXPECT_LT(ms(GpuTimedPass::PathTrace), 0.0F);
    // Both averages start at the model's arrival or the switch; llvmpipe compiles the deferred pair on first use.
    GTEST_LOG_(INFO) << "forward " << forward_ms << " ms; deferred G-buffer " << ms(GpuTimedPass::GBuffer)
                     << " ms, lighting " << ms(GpuTimedPass::DeferredLighting)
                     << " ms; Main's average still holds forward frames";
}

// The app presents in Fifo by default; the harness pins VSync off, and a toggle must rebuild the chain both ways.
TEST(GoldenRender, VsyncTogglesBetweenFifoAndAnUncappedMode)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const std::vector<vk::PresentModeKHR> offered = harness.renderer->offeredPresentModes();
    const auto offers = [&offered](vk::PresentModeKHR mode) {
        return std::find(offered.begin(), offered.end(), mode) != offered.end();
    };
    const bool uncapped_offered = offers(vk::PresentModeKHR::eMailbox) || offers(vk::PresentModeKHR::eImmediate);
    const auto expect_uncapped = [&](const char *when) {
        const vk::PresentModeKHR mode = harness.renderer->presentMode();
        if (uncapped_offered) {
            EXPECT_TRUE(mode == vk::PresentModeKHR::eMailbox || mode == vk::PresentModeKHR::eImmediate)
              << when << ": VSync off presented in " << vk::to_string(mode);
        } else {
            EXPECT_EQ(mode, vk::PresentModeKHR::eFifo) << when << ": no uncapped mode offered, so Fifo";
        }
    };
    std::string offered_names;
    for (const vk::PresentModeKHR mode : offered) { offered_names += " " + vk::to_string(mode); }
    GTEST_LOG_(INFO) << "the surface offers" << offered_names << "; VSync off took "
                     << vk::to_string(harness.renderer->presentMode());
    ASSERT_TRUE(Kataglyphis::RenderSettings{}.renderer.vsync) << "VSync must be on by default, as in Rust";
    ASSERT_FALSE(harness.settings.renderer.vsync) << "the goldens run with VSync off";
    expect_uncapped("the harness's first chain");

    harness.render_frames(WARMUP_FRAMES);
    harness.settings.renderer.vsync = true;
    harness.render_frame();
    EXPECT_EQ(harness.renderer->presentMode(), vk::PresentModeKHR::eFifo) << "VSync on did not rebuild the chain";
    uint32_t width = 0;
    uint32_t height = 0;
    EXPECT_FALSE(harness.capture_frame(width, height).empty()) << "no frame after turning VSync on";

    harness.settings.renderer.vsync = false;
    harness.render_frame();
    expect_uncapped("after turning VSync off again");
    EXPECT_FALSE(harness.capture_frame(width, height).empty()) << "no frame after turning VSync off";
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

// The layer reads them at instance creation, so one harness gets sync validation whatever the lane's settings say.
struct ScopedSyncValidation
{
    ScopedEnvVar sync{ "VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "1" };
    // Both extras default off and hide a whole class: a load op after another pass's store, and a shader's reads.
    ScopedEnvVar load_ops{ "VK_KHRONOS_VALIDATION_SYNCVAL_LOAD_OP_AFTER_STORE_OP_VALIDATION", "1" };
    ScopedEnvVar shader_reads{ "VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC", "1" };
};

// Both wrote without a barrier before: the deferred pass's G-buffer stores and back-to-back BLAS builds on one scratch.
TEST(GoldenRender, DeferredFramesAndBlasRebuildsAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    harness.useForwardRaster().rasterizationMode = RasterizationMode::Deferred;
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    harness.render_frames(WARMUP_FRAMES);
    // A second model rebuilds every BLAS in one command buffer through one scratch buffer.
    const auto added = harness.renderer->addModel(UV_TRANSFORM_MODEL, panel_free_card_placement());
    ASSERT_TRUE(added.has_value()) << "adding the second model failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost in the deferred path.";

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - SYNC-HAZARD-WRITE-AFTER-WRITE if a deferred G-buffer store "
         "or a BLAS build's scratch write lost its barrier (DeferredRasterizer.cpp, ASManager.cpp)";
}

// Default sync validation misses both edges: the trace into the sky's blend, and the clouds' compute output into post.
TEST(GoldenRender, CloudCompositeAndTracedSkyAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    harness.useForwardRaster();
    harness.settings.scene.clouds_enabled = true;
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost compositing the clouds.";
    if (harness.renderer->tracesRays()) {
        harness.settings.renderer.raytracing = true;
        harness.render_frames(SETTLE_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost filling the traced frame's sky.";
    }

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - SYNC-HAZARD-READ-AFTER-WRITE if the traced sky lost its barrier "
         "after the trace (SkyBox.cpp) or post after the clouds' dispatch (VulkanRenderer.cpp)";
}

// The one cloud shadow map, rebaked every frame the wind blows, against every mode's lighting read of it.
TEST(GoldenRender, CloudShadowRebakesAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    auto &scene_vars = harness.settings.scene;
    scene_vars.clouds_enabled = true;
    scene_vars.cloud_shadows = true;
    place_cloud_box(scene_vars, glm::vec3(0.0F, 8.0F, 12.0F), glm::vec3(2.5F, 1.5F, 2.5F), 8.0F);
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    // The default wind moves the noise each frame, so each frame rebakes while frames in flight still read the map.
    const auto drifting_frames = [&](int frames) {
        for (int frame = 0; frame < frames; ++frame) {
            harness.settings.time_seconds += 0.1;
            harness.render_frame();
        }
    };
    drifting_frames(WARMUP_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    drifting_frames(SETTLE_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    if (harness.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        drifting_frames(SETTLE_FRAMES);
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        drifting_frames(SETTLE_FRAMES);
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost rebaking the cloud shadow.";

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - SYNC-HAZARD-WRITE-AFTER-READ if the bake lost its barrier "
         "after an earlier frame's lighting, READ-AFTER-WRITE if the lighting lost its own (recordCloudShadowStage)";
}

// Every frame in flight shares the scene targets, so each first write must wait out the last frame's reads of them.
TEST(GoldenRender, SharedSceneTargetsAreFreeOfCrossFrameHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    // Every reader of the HDR target: the histogram's compute pass, bloom's bright pass, post, and FXAA after it.
    renderer_vars.auto_exposure = true;
    renderer_vars.bloom_strength = 0.6F;
    renderer_vars.ssao_strength = 0.7F;
    renderer_vars.fxaaMode = FxaaMode::Always;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    harness.render_frames(WARMUP_FRAMES);
    // Back to back, each mode's first writer follows frames of its own and, on the switch, another mode's.
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    harness.render_frames(SETTLE_FRAMES);
    if (harness.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        harness.render_frames(SETTLE_FRAMES);
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        harness.render_frames(SETTLE_FRAMES);
        renderer_vars.pathTracing = false;
    }
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - SYNC-HAZARD-WRITE-AFTER-READ if a pass's first barrier on the "
         "shared HDR target, G-buffer or FXAA intermediate no longer waits out the previous frame's reads "
         "(Rasterizer.cpp, DeferredRasterizer.cpp, Raytracing.cpp, PathTracing.cpp, PostStage.cpp)";
}

// The resolve reads each mode's depth, the clouds and the last mean, and copies into the HDR target the next stages read.
TEST(GoldenRender, TemporalResolvesAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.temporal_aa = true;
    renderer_vars.auto_exposure = true;
    renderer_vars.bloom_strength = 0.6F;
    // The forward clouds read the prepass's depth, and so does the resolve.
    renderer_vars.ssao_strength = 0.7F;
    const Kataglyphis::TestSupport::ScopedTempDir shots("temporal-hazards");
    ASSERT_FALSE(shots.path().empty());
    harness.renderer->setScreenshotDirectory(shots.path());
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    const auto draw_with_and_without_clouds = [&] {
        auto &scene_vars = harness.settings.scene;
        for (const bool clouds : { false, true }) {
            scene_vars.clouds_enabled = clouds;
            harness.render_frames(SETTLE_FRAMES);
            // A scene that slides draws its motion picture in every frame.
            scene_vars.model_transform_changed = true;
            for (int step = 0; step < SETTLE_FRAMES; ++step) {
                scene_vars.model_position[0] += 0.01F;
                harness.render_frame();
            }
            scene_vars.model_transform_changed = false;
        }
    };
    draw_with_and_without_clouds();
    renderer_vars.ssao_strength = 0.0F;
    draw_with_and_without_clouds();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    draw_with_and_without_clouds();
    if (harness.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        draw_with_and_without_clouds();
    }
    // The shot's frames share one command buffer and follow one another; the swapchain's recreation remakes the pictures.
    renderer_vars.screenshot_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    harness.renderer->waitForScreenshots();
    harness.renderer->recreateSwapChain();
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_EQ(validation_errors.errorCount(), 0) << "synchronization validation logged an error - a barrier of the "
                                                    "resolve's pictures (TemporalStage.cpp) or of the "
                                                    "depth it reads (recordTemporalStage) is gone";
}

// The samples' targets and their resolve, against every reader of the depth it leaves and across every switch.
TEST(GoldenRender, MsaaSwitchesAtRunTimeWithoutAnError)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    renderer_vars.auto_exposure = true;
    renderer_vars.bloom_strength = 0.6F;
    scene_vars.fog_enabled = true;
    const ScopedTempDir shots("msaa-switches");
    ASSERT_FALSE(shots.path().empty());
    harness.renderer->setScreenshotDirectory(shots.path());
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    harness.render_frames(WARMUP_FRAMES);

    const vk::DeviceSize depth_texel = [&harness] {
        const Kataglyphis::SceneTargetFootprint start = harness.renderer->sceneTargetFootprint();
        return start.forward.pixelBytes / (vk::DeviceSize{ start.extent.width } * start.extent.height);
    }();
    ASSERT_GE(depth_texel, 4U) << "the harness starts without SSAO, with one depth";
    // The resolved depth and SSAO's prepass; above one sample the samples' colour and depth and the spread as well.
    const auto expect_forward_targets = [&](bool multisampled, const std::string &when) {
        const Kataglyphis::SceneTargetFootprint footprint = harness.renderer->sceneTargetFootprint();
        const vk::Extent2D extent = harness.renderer->sceneExtent();
        const vk::DeviceSize pixels = static_cast<vk::DeviceSize>(extent.width) * extent.height;
        const bool prepass = renderer_vars.ssao_strength > 0.0F;
        EXPECT_EQ(footprint.forward.images, (prepass ? 2U : 1U) + (multisampled ? 3U : 0U)) << when;
        // The depth and RGBA16F at four samples, and the RG32F spread, over the one-sample depths.
        const vk::DeviceSize samples = multisampled ? 4U * (8U + depth_texel) + 8U : 0U;
        EXPECT_EQ(footprint.forward.pixelBytes, pixels * (depth_texel * (prepass ? 2U : 1U) + samples)) << when;
        // Temporal AA's mean of a smaller scene is a picture of its own, at one sample and at four.
        const bool upscales = renderer_vars.temporal_aa && renderer_vars.render_scale < 1.0F;
        EXPECT_EQ(footprint.color.images, upscales ? 2U : 1U)
          << when << ": the samples resolve into the one HDR target";
    };
    for (const bool ssao : { true, false }) {
        renderer_vars.ssao_strength = ssao ? 0.7F : 0.0F;
        for (const bool clouds : { false, true }) {
            scene_vars.clouds_enabled = clouds;
            scene_vars.cloud_half_resolution = ssao;
            const std::string with =
              std::string(ssao ? "with" : "without") + " SSAO, clouds " + (clouds ? "on" : "off");
            renderer_vars.msaaMode = MsaaMode::Four;
            harness.render_frames(SETTLE_FRAMES);
            expect_forward_targets(true, "four samples " + with);
            EXPECT_EQ(harness.renderer->forwardDepthWasResolved(), clouds)
              << "the clouds alone read the depth here " << with;
            renderer_vars.msaaMode = MsaaMode::Off;
            harness.render_frames(SETTLE_FRAMES);
            expect_forward_targets(false, "one sample " + with);
            EXPECT_FALSE(harness.renderer->forwardDepthWasResolved()) << "one sample needs no resolve " << with;
        }
    }

    // At four samples from here on; a still frame drains nothing, and only the switch did.
    renderer_vars.msaaMode = MsaaMode::Four;
    harness.render_frames(SETTLE_FRAMES);
    const std::uint64_t drains = harness.renderer->deviceIdleWaitCount();
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "a frame that switched nothing drained the device";
    scene_vars.clouds_enabled = false;
    renderer_vars.temporal_aa = true;
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_TRUE(harness.renderer->forwardDepthWasResolved()) << "temporal AA reads the depth without the clouds";
    scene_vars.clouds_enabled = true;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.render_scale = 0.5F;
    harness.render_frames(SETTLE_FRAMES);
    expect_forward_targets(true, "at half scale");
    EXPECT_EQ(harness.renderer->sceneExtent().width, harness.renderer->outputExtent().width / 2U);
    renderer_vars.temporal_aa = false;
    renderer_vars.render_scale = 1.0F;
    harness.resize_window(1000, 640);
    harness.render_frames(SETTLE_FRAMES);
    expect_forward_targets(true, "in a smaller window");
    harness.renderer->recreateSwapChain();
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.shader_hot_reload_triggered = true;
    harness.render_frame();
    renderer_vars.shader_hot_reload_triggered = false;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.screenshot_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    harness.renderer->waitForScreenshots();
    expect_forward_targets(true, "after F12's shot");
    // Another path and a traced frame hold no samples.
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_EQ(harness.renderer->sceneTargetFootprint().forward.images, 0U) << "deferred kept the forward targets";
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(SETTLE_FRAMES);
    expect_forward_targets(true, "back from deferred");
    if (harness.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        harness.render_frames(SETTLE_FRAMES);
        expect_forward_targets(false, "ray traced");
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        harness.render_frames(SETTLE_FRAMES);
        expect_forward_targets(false, "path traced");
        renderer_vars.pathTracing = false;
        harness.render_frames(SETTLE_FRAMES);
        expect_forward_targets(true, "back from path tracing");
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_EQ(validation_errors.errorCount(), 0) << "a frame logged an error - a barrier of the samples or of their "
                                                    "resolve (Rasterizer.cpp, DepthResolvePass.cpp), "
                                                    "or a set or pipeline that a switch of the samples left behind";
}

// The rays read the G-buffer's depth and the TLAS, each pass what the one before wrote, and the lighting the last one.
TEST(GoldenRender, TracedShadowsAndAoAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.render_scale = 0.5F;
    renderer_vars.ssao_strength = 0.7F;
    scene_vars.shadows_enabled = true;
    scene_vars.contact_shadow_length = 0.25F;
    scene_vars.directional_light_angular_size = 5.0F;
    const Kataglyphis::TestSupport::ScopedTempDir shots("traced-occlusion-hazards");
    ASSERT_FALSE(shots.path().empty());
    harness.renderer->setScreenshotDirectory(shots.path());
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    const auto draw_still_and_moving = [&] {
        harness.render_frames(SETTLE_FRAMES);
        // A scene that slides updates its TLAS in the command buffer that traces it.
        scene_vars.model_transform_changed = true;
        for (int step = 0; step < SETTLE_FRAMES; ++step) {
            scene_vars.model_position[0] += 0.01F;
            harness.render_frame();
        }
        scene_vars.model_transform_changed = false;
    };
    // SSAO runs beside the rays in the first two for what they leave to it: the sky's share, then the contact shadows.
    struct Pick
    {
        bool sun;
        bool sky;
    };
    for (const Pick pick : { Pick{ true, false }, Pick{ false, true }, Pick{ true, true } }) {
        renderer_vars.traced_shadows = pick.sun;
        renderer_vars.traced_ao = pick.sky;
        draw_still_and_moving();
    }
    renderer_vars.temporal_aa = true;
    draw_still_and_moving();
    // A traced mode and back: its frames read the TLAS elsewhere, and the pictures are retired and made again.
    renderer_vars.raytracing = true;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.raytracing = false;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.shader_hot_reload_triggered = true;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.screenshot_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    harness.renderer->waitForScreenshots();
    harness.renderer->recreateSwapChain();
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - a barrier of the traced occlusion's steps "
         "(TracedOcclusionStage.cpp), or of the TLAS or depth its rays read, is gone";
}

// Switches, the drawn sizes and reloaded shaders each make the pyramids or their pipelines anew.
TEST(GoldenRender, ReflectionsAndBentNormalsAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    // A coated card is a layered mesh, drawn once more ahead of the pyramids; the pane takes the picture after them.
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_coated_card.gltf", [](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_clearcoat", "KHR_materials_transmission" });
        nlohmann::json coat = gltf["materials"][0];
        nlohmann::json pane = coat;
        coat["extensions"]["KHR_materials_clearcoat"]["clearcoatFactor"] = 1.0;
        pane["extensions"]["KHR_materials_transmission"]["transmissionFactor"] = 1.0;
        make_card_scene(gltf,
          { coat, pane },
          { { 0U, upright_card(glm::vec3(0.0F), 1.0F) }, { 1U, upright_card(glm::vec3(0.0F, 0.0F, 0.3F), 0.5F) } });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the coated card";
    const std::string scene_path = scene->string();
    const ScopedModelOverride use_scene(scene_path.c_str());
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.render_scale = 0.5F;
    renderer_vars.ssao_strength = 0.7F;
    // From the first frame: the layer reports one message id ten times, then goes quiet.
    ScopedValidationErrorCounter validation_errors;
    for (const bool on : { true, false, true }) {
        renderer_vars.reflections = on;
        renderer_vars.bent_normals = on;
        harness.render_frames(SETTLE_FRAMES);
    }
    harness.settings.scene.clouds_enabled = true;
    harness.settings.scene.fog_enabled = true;
    renderer_vars.temporal_aa = true;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.shader_hot_reload_triggered = true;
    harness.render_frames(SETTLE_FRAMES);
    renderer_vars.render_scale = 0.75F;
    harness.render_frames(SETTLE_FRAMES);
    harness.renderer->recreateSwapChain();
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "a barrier of the reflections (ReflectionStage.cpp), of the layered meshes under them, of the glass over them "
         "or of SSAO is gone";
}

// The picks belong to the deferred path: every other picture keeps its bytes, and that one gets them back.
TEST(GoldenRender, TracedPicksChangeOnlyTheDeferredPathAndOnlyWhileOn)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    // A device whose compute pass walks a BVH traces its modes, but has no ray queries for the shares.
    for (const bool compute : { false, true }) {
        const ScopedEnvVar traversal("KATAGLYPHIS_FORCE_COMPUTE_BVH", compute ? "1" : "");
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        auto &renderer_vars = harness.useForwardRaster();
        harness.settings.scene.shadows_enabled = true;
        renderer_vars.ssao_strength = 0.7F;
        const bool traces = harness.renderer->supportsHardwareRaytracing();
        EXPECT_FALSE(compute && traces);
        uint32_t width = 0;
        uint32_t height = 0;
        const auto capture = [&](RasterizationMode path, bool raytracing, bool picks) {
            renderer_vars.rasterizationMode = path;
            renderer_vars.raytracing = raytracing;
            renderer_vars.traced_shadows = picks;
            renderer_vars.traced_ao = picks;
            harness.render_frames(SETTLE_FRAMES);
            return harness.capture_frame(width, height);
        };
        const std::vector<uint8_t> forward = capture(RasterizationMode::Forward, false, false);
        ASSERT_FALSE(forward.empty());
        EXPECT_EQ(harness.feedback.offersTracedOcclusion, traces)
          << "the editor offers what the device lacks, or hides it";
        EXPECT_EQ(capture(RasterizationMode::Forward, false, true), forward) << "the forward path has no traced shares";
        EXPECT_EQ(harness.renderer->sceneTargetFootprint().tracedOcclusionBytes, 0U);
        const std::vector<uint8_t> deferred = capture(RasterizationMode::Deferred, false, false);
        const std::vector<uint8_t> picked = capture(RasterizationMode::Deferred, false, true);
        if (traces) {
            EXPECT_NE(picked, deferred) << "the picks do nothing";
        } else {
            EXPECT_EQ(picked, deferred) << "without ray query the maps and SSAO stay";
        }
        if (harness.renderer->tracesRays()) {
            const std::vector<uint8_t> ray_traced = capture(RasterizationMode::Deferred, true, false);
            EXPECT_EQ(capture(RasterizationMode::Deferred, true, true), ray_traced)
              << "a traced mode has shadows of its own";
        }
        EXPECT_EQ(capture(RasterizationMode::Deferred, false, false), deferred)
          << "a pick that is off again left a trace";
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
    }
}

// The fog's one volume, filled every frame from the cascades and the clouds' shadow while earlier frames still read it.
TEST(GoldenRender, FogVolumesAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    auto &scene_vars = harness.settings.scene;
    scene_vars.clouds_enabled = true;
    scene_vars.cloud_shadows = true;
    place_cloud_box(scene_vars, glm::vec3(0.0F, 8.0F, 12.0F), glm::vec3(2.5F, 1.5F, 2.5F), 8.0F);
    scene_vars.fog_enabled = true;
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    // The wind moves the clouds each frame, so each frame fills their shadow and the volume anew.
    const auto drifting_frames = [&](int frames) {
        for (int frame = 0; frame < frames; ++frame) {
            harness.settings.time_seconds += 0.1;
            harness.render_frame();
        }
    };
    drifting_frames(WARMUP_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    drifting_frames(SETTLE_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    if (harness.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        drifting_frames(SETTLE_FRAMES);
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        drifting_frames(SETTLE_FRAMES);
        renderer_vars.pathTracing = false;
    }
    // Every set names the volume again after the swapchain's recreation.
    harness.renderer->recreateSwapChain();
    drifting_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost filling the fog's volume.";

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - SYNC-HAZARD-WRITE-AFTER-READ if the fill lost its barrier after "
         "an earlier frame's passes, READ-AFTER-WRITE if they lost theirs (recordFogStage) or the fill the one after "
         "the cascades (CascadedShadowMap.cpp)";
}

// Nothing else recreates the swapchain, so a dangling fence or stale framebuffer would pass every other test.
TEST(GoldenRender, SwapchainRecreationKeepsRendering)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());
    const double before_luma = mean_luminance(before);

    // The window does not resize, so the recreated frame must be equivalent.
    harness.renderer->recreateSwapChain();
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during swapchain recreation.";

    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost after swapchain recreation.";

    uint32_t width2 = 0;
    uint32_t height2 = 0;
    const std::vector<uint8_t> after = harness.capture_frame(width2, height2);
    ASSERT_FALSE(after.empty());
    EXPECT_EQ(width, width2);
    EXPECT_EQ(height, height2);

    // The tolerance absorbs overlay jitter; a black or half-torn frame swings far beyond it.
    const double after_luma = mean_luminance(after);
    EXPECT_NEAR(after_luma, before_luma, 20.0)
      << "Mean luminance changed too much across swapchain recreation (before=" << before_luma
      << ", after=" << after_luma << ") - the recreated swapchain is not rendering the same scene.";
}

// With the camera, its lens and planes, the sun and the mode all changed, the saved view brings its very picture back.
TEST(GoldenRender, ASavedViewBringsItsPictureBackInThisRunAndTheNext)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("golden-saved-view");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path file = dir.path() / "dinosaurs-dinosaurs.json";
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> saved;
    // Pixels off by more than a rounding of either frame.
    const auto pixels_apart = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
        size_t apart = 0;
        for (size_t pixel = 0; pixel < a.size() / 4U; ++pixel) { apart += channel_delta(a, b, pixel) > 1 ? 1U : 0U; }
        return apart;
    };
    const auto ask = [](EngineHarness &harness, Kataglyphis::ViewAction action) {
        harness.settings.scene.view_request = { .action = action, .row = 0 };
        harness.render_frames(SETTLE_FRAMES);
    };
    {
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        const ScopedValidationErrorCounter validation;
        harness.renderer->keepViewsIn(dir.path());
        auto &scene_vars = harness.settings.scene;
        scene_vars.shadows_enabled = true;
        harness.useForwardRaster().rasterizationMode = RasterizationMode::Deferred;
        harness.camera->set_camera_position(glm::vec3(9.0F, 8.0F, 19.0F));
        harness.camera->set_orientation(-115.0F, -20.0F);
        harness.camera->set_near_plane(0.2F);
        harness.camera->set_far_plane(120.0F);
        scene_vars.camera_fov = 38.0F;
        scene_vars.directional_light_direction[0] = 0.8F;
        scene_vars.directional_light_direction[1] = 0.9F;
        scene_vars.directional_light_direction[2] = -0.4F;
        harness.render_frames(WARMUP_FRAMES);
        saved = harness.capture_frame(width, height);
        ASSERT_EQ(saved.size(), static_cast<size_t>(width) * height * 4U);
        ASSERT_GT(luminance_stddev(saved), kFrameMinStddev) << "the view shows nothing that could come back";
        ask(harness, Kataglyphis::ViewAction::Save);
        ASSERT_EQ(harness.feedback.savedViews.size(), 1U);
        ASSERT_TRUE(harness.feedback.notice.empty()) << harness.feedback.notice;

        harness.useForwardRaster();
        frame_golden_view(*harness.camera);
        scene_vars.camera_fov = 60.0F;
        scene_vars.directional_light_direction[0] = -1.0F;
        scene_vars.directional_light_direction[2] = 0.5F;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<uint8_t> away = harness.capture_frame(width, height);
        ASSERT_EQ(away.size(), saved.size());
        ASSERT_GT(pixels_apart(saved, away), away.size() / 4U / 10U) << "the other view looks like the saved one";

        ask(harness, Kataglyphis::ViewAction::Show);
        const std::vector<uint8_t> shown = harness.capture_frame(width, height);
        ASSERT_EQ(shown.size(), saved.size());
        EXPECT_EQ(pixels_apart(saved, shown), 0U) << "the shown view draws another picture than the saved one";
        EXPECT_EQ(harness.settings.renderer.rasterizationMode, RasterizationMode::Deferred);
        EXPECT_EQ(validation.errorCount(), 0) << "showing a view raised validation errors";
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
    }

    // --view's way: the file read before the engine is up, the view shown once the scene is in.
    const Kataglyphis::LoadedView loaded = Kataglyphis::loadView(std::filesystem::path(file).concat("#View"));
    ASSERT_TRUE(loaded.view.has_value()) << loaded.problem;
    EngineHarness next;
    next.settings.scene.shadows_enabled = true;
    next.renderer->startAtView(*loaded.view);
    next.render_frames(WARMUP_FRAMES);
    const std::vector<uint8_t> started = next.capture_frame(width, height);
    ASSERT_FALSE(next.renderer->hasDeviceLost());
    ASSERT_EQ(started.size(), saved.size());
    EXPECT_EQ(pixels_apart(saved, started), 0U) << "a start at the view draws another picture than the saved one";
}

// A scene with its own camera starts at it (owner rule), and its credit reaches the About window's feedback.
TEST(GoldenRender, ASceneWithItsOwnCameraIsDrawnFromIt)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("golden-scene-camera");
    const std::filesystem::path model = write_card_camera_model(dir.path());

    ScopedModelOverride card(model.string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(harness.scene->getModelCount(), 1U) << "the card did not load";

    EXPECT_NEAR(glm::distance(harness.camera->get_camera_position(), glm::vec3(101.0F, 1.0F, 10.0F)), 0.0F, 1e-3F);
    EXPECT_NEAR(glm::dot(harness.camera->get_camera_direction(), glm::vec3(0.0F, 0.0F, -1.0F)), 1.0F, 1e-5F);
    EXPECT_EQ(harness.feedback.loadedModelCredit, "Card by Somebody, CC0");
    // The renderer sets the lens from the Camera tab every frame, so the framing's must reach the tab.
    EXPECT_NEAR(harness.settings.scene.camera_fov, glm::degrees(0.4F), 1e-3F);
    EXPECT_NEAR(harness.camera->get_fov(), glm::degrees(0.4F), 1e-3F);
    // The fly speed too, fitted to the card's 2.8-unit diagonal (OxidANT's quarter per second), not the default 10.
    EXPECT_LT(harness.settings.scene.camera_fly_speed, 1.0F);
    EXPECT_FLOAT_EQ(harness.camera->get_movement_speed(), harness.settings.scene.camera_fly_speed);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> rgba = harness.capture_frame(width, height);
    ASSERT_EQ(rgba.size(), static_cast<size_t>(width) * height * 4U);
    // The card fills the middle of the frame only when it is drawn from its own camera.
    const size_t centre = (static_cast<size_t>(height / 2U) * width + width / 2U) * 4U;
    const int red = rgba[centre];
    const int green = rgba[centre + 1U];
    const int blue = rgba[centre + 2U];
    EXPECT_GT(red, 2 * green + 40) << "centre " << red << ", " << green << ", " << blue;
    EXPECT_GT(red, 2 * blue + 40) << "centre " << red << ", " << green << ", " << blue;
    // The 2-unit card at 10 units spans 2 / (20 tan 0.2) = 0.493 of a 0.4 rad frame, 0.241 of a 45 degree one.
    size_t card_rows = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const size_t pixel = (static_cast<size_t>(y) * width + width / 2U) * 4U;
        if (rgba[pixel] > 2 * rgba[pixel + 1U] + 40 && rgba[pixel] > 2 * rgba[pixel + 2U] + 40) { ++card_rows; }
    }
    const double share = static_cast<double>(card_rows) / static_cast<double>(height);
    EXPECT_NEAR(share, 2.0 / (20.0 * std::tan(0.2)), 0.02) << card_rows << " of " << height << " rows";
}

// Colours are read as light, so 0.25 shows as the display's 137; every other value is the code it is read off by.
TEST(GoldenRender, EveryDebugViewShowsTheStatedCodeOnBothRasterPaths)
{
    SKIP_WITHOUT_GPU();

    // The front card's normal is (0.6, 0, 0.8); the white card behind it is the scene's far end, twice as far away.
    const auto scene = write_debug_cards("kataglyphis_debug_views.gltf",
      { told_apart_material(), nlohmann::json::object() },
      { { 0, card_node(glm::vec3(0.0F), glm::vec3(0.8F, 0.0F, -0.6F), glm::vec3(0.0F, 1.0F, 0.0F)) },
        { 1, facing_card(glm::vec3(0.0F, 0.0F, -4.0F), 3.0F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    look_from_the_front(harness);
    harness.settings.scene.num_shadow_cascades = 1;
    harness.settings.scene.shadow_resolution_changed = true;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the cards did not load";
    const ScopedValidationErrorCounter validation;

    // Off the diagonal, which is an edge of the wireframe.
    const glm::vec3 face(0.24F, -0.1F, -0.18F);
    struct Expected
    {
        DebugView view;
        Code code;
        glm::vec3 point{ 0.0F };
    };
    const std::array expected = {
        Expected{ DebugView::BaseColor, { 137, 188, 225 } },
        Expected{ DebugView::Normal, { 204, 128, 230 } },
        Expected{ DebugView::Roughness, { 128, 128, 128 } },
        Expected{ DebugView::Metallic, { 64, 64, 64 } },
        // 4 shows as 1.
        Expected{ DebugView::Emissive, { 99, 0, 255 } },
        Expected{ DebugView::Occlusion, { 191, 191, 191 } },
        Expected{ DebugView::DielectricReflectance, { 56, 137, 255 } },
        Expected{ DebugView::Depth, { 128, 128, 128 } },
        Expected{ DebugView::ShadowCascades, { 255, 64, 64 } },
        Expected{ DebugView::Wireframe, kWireFace, face },
    };
    ASSERT_EQ(expected.size() + 1U, Kataglyphis::VulkanRendererInternals::debugViewRows().size())
      << "a view is missing";
    for (const RasterizationMode path : kRasterPaths) {
        for (const Expected &row : expected) {
            const PlacedFrame frame = placed_frame(harness, row.view, path);
            ASSERT_FALSE(frame.rgba.empty());
            const Code shown = frame.at(row.point);
            EXPECT_LE(apart(shown, row.code), kCodeRounding) << label_of(row.view) << ", " << path_name(path) << ": "
                                                             << text_of(shown) << ", not " << text_of(row.code);
            EXPECT_EQ(frame.at(2U, 2U), (Code{ 0, 0, 0 })) << label_of(row.view) << ": the background";
        }
        const Code far_end = placed_frame(harness, DebugView::Depth, path).at(glm::vec3(1.35F, 0.4F, -4.0F));
        EXPECT_LE(apart(far_end, { 0, 0, 0 }), kCodeRounding) << path_name(path) << ": " << text_of(far_end);
    }
    EXPECT_EQ(validation.errorCount(), 0) << "a debug view raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// An unlit surface has no metallic, a blended one shows its whole value, and a clear one what lies behind it.
TEST(GoldenRender, ADebugViewShowsOneSurfacesValueThroughUnlitBlendedAndClearCards)
{
    SKIP_WITHOUT_GPU();

    nlohmann::json unlit = told_apart_material();
    unlit["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
    const glm::vec3 unlit_card(-1.2F, 0.0F, 0.0F);
    const glm::vec3 half_card(0.0F);
    const glm::vec3 clear_card(1.2F, 0.0F, 0.0F);
    const auto scene = write_debug_cards("kataglyphis_debug_blend.gltf",
      { unlit, told_apart_material(0.5), told_apart_material(0.0), nlohmann::json::object() },
      { { 0, facing_card(unlit_card, 1.0F) },
        { 1, facing_card(half_card, 1.0F) },
        { 2, facing_card(clear_card, 1.0F) },
        { 3, facing_card(glm::vec3(0.0F, 0.0F, -4.0F), 9.0F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    look_from_the_front(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the cards did not load";

    struct Expected
    {
        const char *card;
        glm::vec3 point;
        DebugView view;
        Code code;
    };
    const std::array expected = {
        Expected{ "unlit", unlit_card, DebugView::Metallic, { 0, 0, 0 } },
        Expected{ "unlit", unlit_card, DebugView::BaseColor, { 137, 188, 225 } },
        Expected{ "half", half_card, DebugView::BaseColor, { 137, 188, 225 } },
        Expected{ "half", half_card, DebugView::Roughness, { 128, 128, 128 } },
        Expected{ "clear", clear_card, DebugView::BaseColor, { 255, 255, 255 } },
    };
    for (const RasterizationMode path : kRasterPaths) {
        for (const Expected &row : expected) {
            const Code shown = placed_frame(harness, row.view, path).at(row.point);
            EXPECT_LE(apart(shown, row.code), kCodeRounding)
              << label_of(row.view) << " of the " << row.card << " card, " << path_name(path) << ": " << text_of(shown)
              << ", not " << text_of(row.code);
        }
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// A floor that runs away from the camera passes through the three maps in their order, 15 units each.
TEST(GoldenRender, TheCascadeViewShowsRedGreenAndBlueFromTheCameraOn)
{
    SKIP_WITHOUT_GPU();

    const auto scene = write_debug_cards("kataglyphis_debug_floor.gltf",
      { nlohmann::json::object() },
      { { 0, card_node(glm::vec3(0.0F), glm::vec3(60.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -60.0F)) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the floor";
    const std::string scene_path = scene->string();
    const ScopedModelOverride floor(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    // 12 degrees down from 5.2 units: the lowest pixel sees the floor 8.5 units ahead.
    harness.camera->set_camera_position(glm::vec3(0.0F, 5.2F, 24.45F));
    harness.camera->set_orientation(-90.0F, -12.0F);
    auto &scene_vars = harness.settings.scene;
    scene_vars.num_shadow_cascades = 3;
    scene_vars.cascade_split_lambda = 0.0F;
    scene_vars.shadow_resolution_changed = true;
    harness.render_frames(1);
    // After the load, whose framing brings a shadow distance of its own.
    scene_vars.shadow_distance = 45.0F;
    harness.render_frames(WARMUP_FRAMES);

    const std::vector<Code> maps = { { 255, 64, 64 }, { 64, 255, 64 }, { 64, 64, 255 } };
    const auto codes_upwards = [](const PlacedFrame &frame) {
        std::vector<Code> seen;
        for (uint32_t y = frame.height; y-- > 0U;) {
            const Code code = frame.at(frame.width / 2U, y);
            if (seen.empty() || seen.back() != code) { seen.push_back(code); }
        }
        return seen;
    };
    const auto text = [](const std::vector<Code> &codes) {
        std::string all;
        for (const Code &code : codes) { all += text_of(code); }
        return all;
    };
    for (const RasterizationMode path : kRasterPaths) {
        std::vector<Code> seen = codes_upwards(placed_frame(harness, DebugView::ShadowCascades, path));
        ASSERT_GE(seen.size(), maps.size()) << path_name(path) << ": " << text(seen);
        seen.resize(maps.size());
        EXPECT_EQ(seen, maps) << path_name(path) << ": " << text(seen);
    }
    // Without shadows no map covers the floor.
    scene_vars.shadows_enabled = false;
    const Code without = codes_upwards(placed_frame(harness, DebugView::ShadowCascades, RasterizationMode::Forward))[0];
    EXPECT_LE(apart(without, { 128, 128, 128 }), kCodeRounding) << text_of(without);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Everything that lights, veils or moves a picture is on at once, under each tonemapper: not one byte changes.
TEST(GoldenRender, NoEffectBendsADebugView)
{
    SKIP_WITHOUT_GPU();

    const auto scene = write_debug_cards("kataglyphis_debug_effects.gltf",
      { told_apart_material(), nlohmann::json::object() },
      { { 0, facing_card(glm::vec3(0.0F), 1.0F) }, { 1, facing_card(glm::vec3(0.0F, 0.0F, -4.0F), 3.0F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    look_from_the_front(harness);
    harness.render_frames(WARMUP_FRAMES);

    const Kataglyphis::RenderSettings plain = harness.settings;
    Kataglyphis::RenderSettings effects = harness.settings;
    effects.renderer.exposure_ev = 2.0F;
    effects.renderer.auto_exposure = true;
    effects.renderer.bloom_strength = 1.0F;
    effects.renderer.ssao_strength = 1.0F;
    effects.renderer.temporal_aa = true;
    effects.renderer.fxaaMode = FxaaMode::Always;
    effects.renderer.dither = true;
    effects.scene.clouds_enabled = true;
    effects.scene.cloud_shadows = true;
    place_cloud_box(effects.scene, glm::vec3(0.0F), glm::vec3(3.0F), 1.0F);
    effects.scene.fog_enabled = true;
    effects.scene.fog_density = 0.9F;
    effects.scene.atmosphere_enabled = true;
    effects.scene.contact_shadow_length = 0.5F;
    const ScopedValidationErrorCounter validation;
    for (const RasterizationMode path : kRasterPaths) {
        for (const DebugView view : { DebugView::BaseColor, DebugView::Depth, DebugView::Wireframe }) {
            harness.settings = plain;
            const PlacedFrame alone = placed_frame(harness, view, path);
            ASSERT_FALSE(alone.rgba.empty());
            for (const Tonemapper tonemapper : { Tonemapper::Aces, Tonemapper::PbrNeutral, Tonemapper::Agx }) {
                harness.settings = effects;
                harness.settings.renderer.tonemapper = tonemapper;
                std::ignore = placed_frame(harness, view, path);
                harness.settings.time_seconds += 0.5;
                EXPECT_TRUE(placed_frame(harness, view, path).rgba == alone.rgba)
                  << label_of(view) << ", " << path_name(path) << ", tonemapper " << static_cast<int>(tonemapper)
                  << ": the picture changed";
            }
            EXPECT_EQ(
              harness.renderer->renderStageRegistry().lastRecorded(), (std::vector<std::string>{ "main", "post" }))
              << label_of(view) << ": a pass ran that no debug view shows";
        }
    }
    EXPECT_EQ(validation.errorCount(), 0) << "an effect behind a debug view raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The eye is still adapting when the views come, which stand between two frames of one moment.
TEST(GoldenRender, ADebugViewLeavesTheLitPictureAndItsAdaptedExposureAsTheyWere)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.auto_exposure = true;
    // Far from where it settles, so a step of the clock shows.
    renderer_vars.exposure_ev = -4.0F;
    renderer_vars.bloom_strength = 0.5F;
    harness.render_frames(WARMUP_FRAMES);
    for (const RasterizationMode path : kRasterPaths) {
        for (int frame = 0; frame < SETTLE_FRAMES; ++frame) {
            harness.settings.time_seconds += 0.05;
            std::ignore = placed_frame(harness, DebugView::Off, path);
        }
        // The clock stands, so the exposure does too.
        const std::vector<uint8_t> before = placed_frame(harness, DebugView::Off, path).rgba;
        ASSERT_FALSE(before.empty());
        ASSERT_TRUE(placed_frame(harness, DebugView::Off, path).rgba == before) << path_name(path) << ": unsettled";
        for (const auto &row : Kataglyphis::VulkanRendererInternals::debugViewRows()) {
            if (row.view == DebugView::Off) { continue; }
            harness.settings.time_seconds += 0.5;
            EXPECT_FALSE(placed_frame(harness, row.view, path).rgba == before) << row.label << " shows the lit picture";
        }
        EXPECT_TRUE(placed_frame(harness, DebugView::Off, path).rgba == before)
          << path_name(path) << ": the views changed the lit picture";
        harness.settings.time_seconds += 0.5;
        std::ignore = placed_frame(harness, DebugView::Off, path);
        EXPECT_FALSE(placed_frame(harness, DebugView::Off, path).rgba == before)
          << path_name(path) << ": half a second no longer moves the exposure, so nothing above held it";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Rims and diagonals over grey faces: a face hides the edges behind it, and glass, which has none, hides nothing.
TEST(GoldenRender, TheWireframeDrawsTheEdgesAndLeavesTheFaces)
{
    SKIP_WITHOUT_GPU();

    const glm::vec3 pane(-1.8F, 0.0F, 0.0F);
    const auto scene = write_debug_cards("kataglyphis_debug_wireframe.gltf",
      { nlohmann::json::object(), told_apart_material(0.5) },
      { { 0, facing_card(glm::vec3(0.0F), 1.0F) },
        { 0, facing_card(glm::vec3(0.0F, 0.0F, -4.0F), 3.0F) },
        { 0, facing_card(glm::vec3(0.4F, 0.4F, -0.5F), 1.0F) },
        { 1, facing_card(pane, 1.0F) },
        { 0, facing_card(pane + glm::vec3(0.0F, 0.0F, -0.5F), 0.5F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const auto smaller = write_debug_cards("kataglyphis_debug_wireframe_next.gltf",
      { nlohmann::json::object() },
      { { 0, facing_card(glm::vec3(0.0F), 0.6F) } });
    ASSERT_TRUE(smaller.has_value()) << "could not write the card that replaces them";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    look_from_the_front(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the cards did not load";
    const ScopedValidationErrorCounter validation;

    const std::array edges = {
        std::pair{ "the front card's right rim", glm::vec3(0.5F, -0.1F, 0.0F) },
        std::pair{ "its left rim", glm::vec3(-0.5F, 0.1F, 0.0F) },
        std::pair{ "its top", glm::vec3(0.1F, 0.5F, 0.0F) },
        std::pair{ "its foot", glm::vec3(0.1F, -0.5F, 0.0F) },
        std::pair{ "its diagonal", glm::vec3(0.25F, 0.25F, 0.0F) },
        std::pair{ "the far card's top", glm::vec3(-0.6F, 1.5F, -4.0F) },
        std::pair{ "the half-hidden card's rim above the front one", glm::vec3(-0.1F, 0.75F, -0.5F) },
        std::pair{ "the pane's rim", pane + glm::vec3(0.5F, -0.1F, 0.0F) },
        std::pair{ "the rim of the card behind the pane", pane + glm::vec3(0.25F, -0.1F, -0.5F) },
    };
    const std::array faces = {
        std::tuple{ "the front card", glm::vec3(0.3F, -0.1F, 0.0F), kWireFace },
        std::tuple{ "the far card", glm::vec3(1.35F, -0.6F, -4.0F), kWireFace },
        std::tuple{ "the card behind the pane", pane + glm::vec3(0.1F, -0.1F, -0.5F), kWireFace },
        std::tuple{ "the pane beside that card", pane + glm::vec3(-0.35F, -0.1F, 0.0F), Code{ 0, 0, 0 } },
    };
    for (const RasterizationMode path : kRasterPaths) {
        look_from_the_front(harness);
        const PlacedFrame frame = placed_frame(harness, DebugView::Wireframe, path);
        ASSERT_FALSE(frame.rgba.empty());
        for (const auto &[name, point] : edges) {
            EXPECT_TRUE(frame.has_edge(point)) << path_name(path) << ": no edge at " << name;
        }
        for (const auto &[name, point, code] : faces) {
            const Code shown = frame.at(point);
            EXPECT_LE(apart(shown, code), kCodeRounding) << path_name(path) << ", " << name << ": " << text_of(shown);
        }
        EXPECT_FALSE(frame.has_edge(glm::vec3(-0.1F, 0.2F, -0.5F)))
          << path_name(path) << ": a rim shows through the front card";
        size_t drawn = 0;
        size_t face = 0;
        for (size_t pixel = 0; pixel < frame.rgba.size() / 4U; ++pixel) {
            const Code shown = { frame.rgba[pixel * 4U], frame.rgba[pixel * 4U + 1U], frame.rgba[pixel * 4U + 2U] };
            drawn += PlacedFrame::is_edge(shown) ? 1U : 0U;
            face += apart(shown, kWireFace) <= kCodeRounding ? 1U : 0U;
        }
        GTEST_LOG_(INFO) << path_name(path) << ": " << drawn << " edge pixels, " << face << " face pixels";
        EXPECT_GT(drawn, 2000U) << path_name(path) << ": the edges are thinner than a pixel";
        EXPECT_GT(face, 10U * drawn) << path_name(path) << ": the edges cover the faces";
    }

    // At four samples an edge covers a part of its pixels, whose colour then lies between the edge's and the face's.
    harness.settings.renderer.msaaMode = MsaaMode::Four;
    const PlacedFrame smooth = placed_frame(harness, DebugView::Wireframe, RasterizationMode::Forward);
    size_t mixed = 0;
    for (size_t pixel = 0; pixel < smooth.rgba.size() / 4U; ++pixel) {
        const Code shown = { smooth.rgba[pixel * 4U], smooth.rgba[pixel * 4U + 1U], smooth.rgba[pixel * 4U + 2U] };
        const bool drawn = apart(shown, Code{ 0, 0, 0 }) > kCodeRounding && apart(shown, kWireFace) > kCodeRounding;
        mixed += drawn ? 1U : 0U;
    }
    EXPECT_GT(mixed, 2000U) << "MSAA lost the edges";
    harness.settings.renderer.msaaMode = MsaaMode::Off;

    // Another scene's edges are its own.
    harness.scene->beginModelReplaceAsync(smaller->string());
    harness.wait_for_model();
    look_from_the_front(harness);
    for (const RasterizationMode path : kRasterPaths) {
        const PlacedFrame frame = placed_frame(harness, DebugView::Wireframe, path);
        EXPECT_TRUE(frame.has_edge(glm::vec3(0.3F, 0.1F, 0.0F))) << path_name(path) << ": the new card has no rim";
        EXPECT_FALSE(frame.has_edge(glm::vec3(0.5F, -0.1F, 0.0F)))
          << path_name(path) << ": the last scene's rim stayed";
    }
    EXPECT_EQ(validation.errorCount(), 0) << "the wireframe raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// A floor seen at 8 degrees covers a sixteenth of its distance in one pixel, and still hides none of its own edges.
TEST(GoldenRender, ASlantedFaceDoesNotHideItsOwnEdges)
{
    SKIP_WITHOUT_GPU();

    const auto floor_card = [](float x, float z, bool mirrored) {
        nlohmann::json node =
          card_node(glm::vec3(x, 0.0F, z), glm::vec3(1.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -1.0F));
        // The other half of the floor is a mirrored card, whose triangles wind the other way round.
        if (mirrored) { node["matrix"][0] = -1.0; }
        return node;
    };
    const auto scene = write_debug_cards("kataglyphis_debug_slanted.gltf",
      { nlohmann::json::object() },
      { { 0, floor_card(-0.5F, -0.5F, false) },
        { 0, floor_card(-0.5F, 0.5F, false) },
        { 0, floor_card(0.5F, -0.5F, true) },
        { 0, floor_card(0.5F, 0.5F, true) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the floor";
    const std::string scene_path = scene->string();
    const ScopedModelOverride floor(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    // Turned by 10 degrees, so the lines cross the rows of pixels and lie now above and now below their centres.
    harness.camera->set_camera_position(glm::vec3(-0.688F, 0.557F, 3.901F));
    harness.camera->set_orientation(-80.0F, -8.0F);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the floor did not load";

    for (const RasterizationMode path : kRasterPaths) {
        const PlacedFrame frame = placed_frame(harness, DebugView::Wireframe, path);
        ASSERT_FALSE(frame.rgba.empty());
        int missing = 0;
        for (const float z : { -1.0F, 0.0F, 1.0F }) {
            for (int step = -95; step <= 95; ++step) {
                missing += frame.has_edge(glm::vec3(static_cast<float>(step) * 0.01F, 0.0F, z)) ? 0 : 1;
            }
        }
        EXPECT_EQ(missing, 0) << path_name(path) << ": of 573 points on the lines";
        const Code face = frame.at(glm::vec3(-0.3F, 0.0F, 0.6F));
        EXPECT_LE(apart(face, kWireFace), kCodeRounding) << path_name(path) << ": " << text_of(face);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// A slanted card, whose box stands out before it, and a wall that hides the box's left half.
TEST(GoldenRender, ADebugBoxIsWholeBeforeTheSceneAndFaintBehindIt)
{
    SKIP_WITHOUT_GPU();

    const auto scene = write_debug_cards("kataglyphis_debug_boxes.gltf",
      { line_ground_material() },
      { { 0, slanted_card() }, { 0, facing_card(glm::vec3(-0.5F, 0.0F, 1.0F), 1.0F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    look_from_the_front(harness);
    harness.settings.renderer.debug_view = DebugView::BaseColor;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the cards did not load";
    const ScopedValidationErrorCounter validation;

    struct Edge
    {
        const char *name;
        float x;
        float z;
        glm::vec3 light;
    };
    const std::array edges = {
        Edge{ "the card's box before the picture's ground", kSlantedReach, kSlantedReach, kMeshBoxLine },
        // The card's own edge, which must not flicker through the scene's box, whose edge this is too.
        Edge{ "the scene's box on the card's edge", kSlantedReach, -kSlantedReach, kSceneBoxLine },
        Edge{ "the card's box behind the wall", -kSlantedReach, kSlantedReach, behind_a_card(kMeshBoxLine) },
        Edge{ "the scene's box", kSlantedReach, 1.0F, kSceneBoxLine },
    };
    for (const RasterizationMode path : kRasterPaths) {
        const PlacedFrame frame = line_frame(harness, { DebugLineSet::Boxes }, path);
        ASSERT_FALSE(frame.rgba.empty());
        for (const Edge &edge : edges) {
            for (int step = -9; step <= 9; ++step) {
                const glm::vec3 point(edge.x, 0.05F * static_cast<float>(step), edge.z);
                EXPECT_TRUE(has_line(frame, point, edge.light))
                  << path_name(path) << ", " << edge.name << " at y " << point.y << ": " << text_of(frame.at(point))
                  << ", not " << text_of(code_of(edge.light));
            }
        }
        EXPECT_FALSE(has_line(frame, glm::vec3(-kSlantedReach, 0.1F, kSlantedReach), kMeshBoxLine))
          << path_name(path) << ": the wall does not hide the box";
    }
    EXPECT_EQ(validation.errorCount(), 0) << "the lines raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// A ball of range 1 and a cone of range 2 that opens by 30 degrees, straight down.
TEST(GoldenRender, ADebugLineShowsWhereALightsRangeAndConeEnd)
{
    SKIP_WITHOUT_GPU();

    const glm::vec3 ball(-1.6F, 0.0F, 0.0F);
    const glm::vec3 top(1.6F, 1.0F, 0.0F);
    const float half = glm::radians(30.0F);
    const auto scene =
      write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_debug_lights.gltf", [&](nlohmann::json &gltf) {
          // Far below the picture, since a model needs a mesh.
          make_card_scene(
            gltf, { line_ground_material() }, { { 0, facing_card(glm::vec3(0.0F, -20.0F, 0.0F), 0.2F) } });
          gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_lights_punctual" });
          gltf["extensions"]["KHR_lights_punctual"]["lights"] = { { { "type", "point" }, { "range", 1.0 } },
              { { "type", "spot" }, { "range", 2.0 }, { "spot", { { "outerConeAngle", half } } } } };
          const auto place = [&](int light, const glm::vec3 &at) {
              nlohmann::json node;
              // Its -z, the way a light shines, points down.
              node["matrix"] = { 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, -1.0, 0.0, 0.0, 1.0, 0.0, 0.0, at.x, at.y, at.z, 1.0 };
              node["extensions"]["KHR_lights_punctual"]["light"] = light;
              gltf["scenes"][0]["nodes"].push_back(gltf["nodes"].size());
              gltf["nodes"].push_back(node);
          };
          place(0, ball);
          place(1, top);
      });
    ASSERT_TRUE(scene.has_value()) << "could not write the lights";
    const std::string scene_path = scene->string();
    const ScopedModelOverride lights(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 7.0F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.settings.renderer.debug_view = DebugView::BaseColor;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the scene did not load";

    std::vector<std::pair<const char *, glm::vec3>> points;
    for (int part = 0; part < 32; ++part) {
        const float angle = glm::radians(360.0F / 32.0F * static_cast<float>(part));
        points.emplace_back("the ball", ball + glm::vec3(std::cos(angle), std::sin(angle), 0.0F));
        const glm::vec3 rim(std::cos(angle), -2.0F * std::cos(half), std::sin(angle));
        points.emplace_back("the cone's rim", top + rim);
    }
    points.emplace_back("the cone's end", top - glm::vec3(0.0F, 2.0F, 0.0F));
    points.emplace_back("the cone's side", top + glm::vec3(0.5F, -std::cos(half), 0.0F));
    for (const RasterizationMode path : kRasterPaths) {
        const PlacedFrame frame = line_frame(harness, { DebugLineSet::LightRanges }, path);
        ASSERT_FALSE(frame.rgba.empty());
        for (const auto &[name, point] : points) {
            EXPECT_TRUE(has_line(frame, point, kLightLine))
              << path_name(path) << ", " << name << " at " << point.x << ", " << point.y << ", " << point.z << ": "
              << text_of(frame.at(point));
        }
        EXPECT_EQ(frame.at(glm::vec3(0.0F, 2.0F, 0.0F)), (Code{ 0, 0, 0 })) << path_name(path) << ": between the two";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Each map's box, by the matrices the shadow pass drew with.
TEST(GoldenRender, TheCascadesShowAsBoxesInRedGreenAndBlue)
{
    SKIP_WITHOUT_GPU();

    const auto scene = write_debug_cards("kataglyphis_debug_cascades.gltf",
      { line_ground_material() },
      { { 0, card_node(glm::vec3(0.0F), glm::vec3(60.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -60.0F)) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the floor";
    const std::string scene_path = scene->string();
    const ScopedModelOverride floor(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    const float pitch = glm::radians(12.0F);
    harness.camera->set_camera_position(25.0F * glm::vec3(0.0F, std::sin(pitch), std::cos(pitch)));
    harness.camera->set_orientation(-90.0F, -12.0F);
    auto &scene_vars = harness.settings.scene;
    const std::array<float, 3> towards_sun = { 0.3F, 1.0F, 0.2F };
    std::copy(towards_sun.begin(), towards_sun.end(), std::begin(scene_vars.directional_light_direction));
    harness.settings.renderer.debug_view = DebugView::BaseColor;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the floor did not load";
    scene_vars.shadow_distance = 60.0F;
    ASSERT_EQ(scene_vars.num_shadow_cascades, 3);

    for (const RasterizationMode path : kRasterPaths) {
        const PlacedFrame frame = line_frame(harness, { DebugLineSet::ShadowCascades }, path);
        ASSERT_FALSE(frame.rgba.empty());
        const auto fit = harness.renderer->cascadeFit();
        ASSERT_EQ(fit.size(), 3U);
        for (size_t cascade = 0; cascade < fit.size(); ++cascade) {
            const glm::mat4 to_world = glm::inverse(fit[cascade].viewProjMatrix);
            const auto corner = [&](unsigned int index) {
                const glm::vec4 world = to_world
                                        * glm::vec4((index & 1U) != 0U ? 1.0F : -1.0F,
                                          (index & 2U) != 0U ? 1.0F : -1.0F,
                                          (index & 4U) != 0U ? 1.0F : 0.0F,
                                          1.0F);
                return glm::vec3(world) / world.w;
            };
            // The cascade's own channel over the two others.
            const auto own = [&](const Code &shown) {
                const int others = std::max(shown[(cascade + 1U) % 3U], shown[(cascade + 2U) % 3U]);
                return shown[cascade] > others + 15;
            };
            int seen = 0;
            int drawn = 0;
            for (const unsigned int bit : { 1U, 2U, 4U }) {
                for (unsigned int index = 0; index < 8U; ++index) {
                    if ((index & bit) != 0U) { continue; }
                    for (int part = 0; part <= 64; ++part) {
                        const glm::vec3 point =
                          glm::mix(corner(index), corner(index | bit), static_cast<float>(part) / 64.0F);
                        if (!shows_point(frame, point)) { continue; }
                        ++seen;
                        const std::vector<Code> codes = codes_near(frame, point);
                        drawn += std::ranges::any_of(codes, own) ? 1 : 0;
                    }
                }
            }
            GTEST_LOG_(INFO) << path_name(path) << ", cascade " << cascade << ": " << drawn << " of " << seen;
            EXPECT_GT(seen, 40) << path_name(path) << ", cascade " << cascade << ": the camera hardly sees its box";
            EXPECT_GE(10 * drawn, 9 * seen) << path_name(path) << ", cascade " << cascade << ": lines are missing";
        }
    }
    scene_vars.shadows_enabled = false;
    const PlacedFrame without = line_frame(harness, { DebugLineSet::ShadowCascades }, RasterizationMode::Forward);
    EXPECT_TRUE(without.rgba == line_frame(harness, {}, RasterizationMode::Forward).rgba)
      << "without shadow maps there is nothing to show";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Held where the camera was: its lines stand in the scene, and what it leaves out is gone although the camera sees it.
TEST(GoldenRender, TheCullingFrustumStaysBehindAndStillCulls)
{
    SKIP_WITHOUT_GPU();

    const glm::vec3 aside(6.0F, 0.0F, 0.0F);
    const auto scene = write_debug_cards("kataglyphis_debug_culling.gltf",
      { line_ground_material() },
      { { 0, facing_card(glm::vec3(0.0F), 1.0F) }, { 0, facing_card(aside, 1.0F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.settings.renderer.debug_view = DebugView::BaseColor;
    const auto stand_at = [&](float z) {
        harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, z));
        harness.camera->set_orientation(-90.0F, 0.0F);
    };
    stand_at(20.0F);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the cards did not load";
    const ScopedValidationErrorCounter validation;

    const Code ground = code_of(glm::vec3(kLineGround));
    for (const RasterizationMode path : kRasterPaths) {
        stand_at(20.0F);
        const PlacedFrame free = line_frame(harness, {}, path);
        ASSERT_FALSE(free.rgba.empty());
        EXPECT_LE(apart(free.at(aside), ground), kLineRounding) << path_name(path) << ": " << text_of(free.at(aside));

        stand_at(4.0F);
        const PlacedFrame inside = line_frame(harness, { DebugLineSet::CullingFrustum }, path);
        const float up = std::tan(glm::radians(harness.camera->get_fov()) * 0.5F);
        const float right = up * static_cast<float>(inside.width) / static_cast<float>(inside.height);
        ASSERT_LT(4.0F * right, 5.5F) << "the held view sees the second card";
        stand_at(20.0F);
        const PlacedFrame held = line_frame(harness, { DebugLineSet::CullingFrustum }, path);
        EXPECT_EQ(held.at(aside), (Code{ 0, 0, 0 })) << path_name(path) << ": outside the held view, and still drawn";
        // Above the held view's near side, whose own lines lie over the card's middle.
        const Code above = held.at(glm::vec3(0.0F, 0.3F, 0.0F));
        EXPECT_LE(apart(above, ground), kLineRounding) << path_name(path) << ": inside, and gone";
        for (const float x : { right, -right }) {
            for (const float y : { up, -up }) {
                for (int depth = 3; depth < 12; ++depth) {
                    const glm::vec3 point =
                      glm::vec3(0.0F, 0.0F, 4.0F) + static_cast<float>(depth) * glm::vec3(x, y, -1.0F);
                    ASSERT_TRUE(shows_point(held, point));
                    EXPECT_TRUE(has_line(held, point, kCullingLine))
                      << path_name(path) << " at " << point.x << ", " << point.y << ", " << point.z << ": "
                      << text_of(held.at(point));
                }
            }
        }
        EXPECT_TRUE(line_frame(harness, {}, path).rgba == free.rgba) << path_name(path) << ": it did not let go";
    }

    // Another scene lets go too: from then on the view it starts at culls, which takes in both cards.
    stand_at(4.0F);
    std::ignore = line_frame(harness, { DebugLineSet::CullingFrustum }, RasterizationMode::Forward);
    stand_at(20.0F);
    harness.scene->beginModelReplaceAsync(scene_path);
    harness.wait_for_model();
    stand_at(20.0F);
    const PlacedFrame next = line_frame(harness, { DebugLineSet::CullingFrustum }, RasterizationMode::Forward);
    EXPECT_LE(apart(next.at(aside), ground), kLineRounding)
      << "the last scene's view still culls: " << text_of(next.at(aside));
    EXPECT_EQ(validation.errorCount(), 0) << "the lines raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The lit picture: a line has one brightness at any exposure, and once off not a byte is left of it.
TEST(GoldenRender, ADebugLineIsAsBrightAtAnyExposureAndLeavesNothingBehind)
{
    SKIP_WITHOUT_GPU();

    const auto scene =
      write_debug_cards("kataglyphis_debug_exposure.gltf", { line_ground_material() }, { { 0, slanted_card() } });
    ASSERT_TRUE(scene.has_value()) << "could not write the card";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    look_from_the_front(harness);
    renderer_vars.bloom_strength = 0.0F;
    renderer_vars.dither = false;
    renderer_vars.fxaaMode = FxaaMode::Off;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the card did not load";

    // White light through the tonemapper; the sky beside the line is brighter or darker with the exposure.
    const Code white = { displayed_byte(1.0F), displayed_byte(1.0F), displayed_byte(1.0F) };
    const auto closest = [&white](const PlacedFrame &frame) {
        const std::vector<Code> codes = codes_near(frame, glm::vec3(kSlantedReach, 0.1F, kSlantedReach));
        return *std::ranges::min_element(codes, {}, [&white](const Code &shown) { return apart(shown, white); });
    };
    for (const RasterizationMode path : kRasterPaths) {
        std::vector<Code> seen;
        renderer_vars.auto_exposure = false;
        for (const float ev : { -4.0F, 0.0F, 4.0F }) {
            renderer_vars.exposure_ev = ev;
            const PlacedFrame before = line_frame(harness, {}, path);
            ASSERT_FALSE(before.rgba.empty());
            const PlacedFrame with = line_frame(harness, { DebugLineSet::Boxes }, path);
            EXPECT_FALSE(with.rgba == before.rgba) << path_name(path) << ", EV " << ev << ": no line";
            seen.push_back(closest(with));
            EXPECT_TRUE(line_frame(harness, {}, path).rgba == before.rgba)
              << path_name(path) << ", EV " << ev << ": the picture changed for good";
        }
        renderer_vars.auto_exposure = true;
        for (int frame = 0; frame < 40; ++frame) {
            harness.settings.time_seconds += 0.5;
            std::ignore = line_frame(harness, { DebugLineSet::Boxes }, path);
        }
        seen.push_back(closest(line_frame(harness, { DebugLineSet::Boxes }, path)));
        for (const Code &shown : seen) {
            GTEST_LOG_(INFO) << path_name(path) << ": a white line shows as " << text_of(shown);
            EXPECT_LE(apart(shown, white), 2 * kLineRounding) << path_name(path) << ": not " << text_of(white);
        }
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Four samples, half the size, an averaged history, a wireframe and reloaded shaders all keep the lines.
TEST(GoldenRender, EveryRasterFrameShowsTheDebugLines)
{
    SKIP_WITHOUT_GPU();

    const auto scene =
      write_debug_cards("kataglyphis_debug_frames.gltf", { line_ground_material() }, { { 0, slanted_card() } });
    ASSERT_TRUE(scene.has_value()) << "could not write the card";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    const ScopedValidationErrorCounter validation;
    // The sky is nearly as bright as the white line before it.
    harness.settings.scene.skybox_enabled = false;
    look_from_the_front(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the card did not load";

    const Kataglyphis::RenderSettings plain = harness.settings;
    const auto expect_lines = [&](RasterizationMode path, const char *when) {
        std::ignore = line_frame(harness, { DebugLineSet::Boxes }, path);
        harness.render_frames(SETTLE_FRAMES);
        const PlacedFrame with = line_frame(harness, { DebugLineSet::Boxes }, path);
        const PlacedFrame without = line_frame(harness, {}, path);
        ASSERT_FALSE(with.rgba.empty());
        const glm::vec3 edge(kSlantedReach, 0.1F, kSlantedReach);
        const std::vector<Code> lined = codes_near(with, edge);
        const std::vector<Code> bare = codes_near(without, edge);
        int change = 0;
        for (size_t pixel = 0; pixel < lined.size(); ++pixel) {
            change = std::max(change, apart(lined[pixel], bare[pixel]));
        }
        EXPECT_GT(change, 40) << path_name(path) << ", " << when << ": no line";
    };
    for (const RasterizationMode path : kRasterPaths) {
        harness.settings = plain;
        expect_lines(path, "as it starts");
        renderer_vars.temporal_aa = true;
        expect_lines(path, "with temporal AA");
        renderer_vars.render_scale = 0.5F;
        expect_lines(path, "with temporal AA at half scale");
        renderer_vars.temporal_aa = false;
        expect_lines(path, "at half scale");
        renderer_vars.render_scale = 1.0F;
        renderer_vars.msaaMode = MsaaMode::Four;
        expect_lines(path, "at four samples");
        renderer_vars.shader_hot_reload_triggered = true;
        harness.render_frame();
        renderer_vars.shader_hot_reload_triggered = false;
        expect_lines(path, "after a shader reload");
        renderer_vars.msaaMode = MsaaMode::Off;
        renderer_vars.debug_view = DebugView::Wireframe;
        expect_lines(path, "over the wireframe");
    }
    EXPECT_EQ(validation.errorCount(), 0) << "the lines raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The lines lie over the traced picture by the depth its rays found, and the path tracer's mean never holds one.
TEST(GoldenRender, ATracedFrameShowsTheDebugLinesWholeBeforeItsSurfacesAndFaintBehind)
{
    SKIP_WITHOUT_GPU();

    const auto scene = write_debug_cards("kataglyphis_debug_traced.gltf",
      { line_ground_material() },
      { { 0, slanted_card() }, { 0, facing_card(glm::vec3(-0.5F, 0.0F, 1.0F), 1.0F) } });
    ASSERT_TRUE(scene.has_value()) << "could not write the cards";
    const std::string scene_path = scene->string();
    const ScopedModelOverride cards(scene_path.c_str());
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "No ray tracing on this device."; }
    auto &renderer_vars = harness.useForwardRaster();
    look_from_the_front(harness);
    renderer_vars.bloom_strength = 0.0F;
    renderer_vars.dither = false;
    renderer_vars.fxaaMode = FxaaMode::Off;
    renderer_vars.pathTracingSamplesPerPixel = 2;
    // A mean that stands still, so that two frames differ by their lines alone.
    renderer_vars.pathTracingTargetSamples = 4;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_GT(harness.feedback.visibility.meshes_total, 0U) << "the cards did not load";
    const ScopedValidationErrorCounter validation;

    const auto distance_to = [](const PlacedFrame &frame, const glm::vec3 &point, const glm::vec3 &light) {
        const Code wanted = { displayed_byte(light.x), displayed_byte(light.y), displayed_byte(light.z) };
        int least = 255;
        for (const Code &shown : codes_near(frame, point)) { least = std::min(least, apart(shown, wanted)); }
        return least;
    };
    for (const int mode : { 1, 2 }) {
        renderer_vars.raytracing = mode == 1;
        renderer_vars.pathTracing = mode == 2;
        harness.render_frames(SETTLE_FRAMES);
        const PlacedFrame plain = line_frame(harness, {}, RasterizationMode::Forward);
        ASSERT_FALSE(plain.rgba.empty());
        ASSERT_EQ(harness.gui->displayedRenderMode(), mode);
        ASSERT_TRUE(line_frame(harness, {}, RasterizationMode::Forward).rgba == plain.rgba) << mode << ": unsettled";
        const PlacedFrame with = line_frame(harness, { DebugLineSet::Boxes }, RasterizationMode::Forward);
        for (int step = -8; step <= 8; ++step) {
            const float y = 0.05F * static_cast<float>(step);
            const glm::vec3 before(kSlantedReach, y, kSlantedReach);
            const glm::vec3 on_card(kSlantedReach, y, -kSlantedReach);
            EXPECT_LE(distance_to(with, before, kMeshBoxLine), 2 * kLineRounding)
              << mode << ", before the ground at y " << y << ": " << text_of(with.at(before));
            EXPECT_LE(distance_to(with, on_card, kSceneBoxLine), 2 * kLineRounding)
              << mode << ", on the card's edge at y " << y << ": " << text_of(with.at(on_card));
            const glm::vec3 hidden(-kSlantedReach, y, kSlantedReach);
            EXPECT_GT(distance_to(with, hidden, kMeshBoxLine), 40) << mode << ": the wall does not hide y " << y;
            const std::vector<Code> lined = codes_near(with, hidden);
            const std::vector<Code> bare = codes_near(plain, hidden);
            int change = 0;
            for (size_t pixel = 0; pixel < lined.size(); ++pixel) {
                change = std::max(change, apart(lined[pixel], bare[pixel]));
            }
            EXPECT_GT(change, 4) << mode << ": nothing shows through the wall at y " << y;
        }
        EXPECT_TRUE(line_frame(harness, {}, RasterizationMode::Forward).rgba == plain.rgba)
          << mode << ": a line is left in the picture";
    }
    EXPECT_EQ(validation.errorCount(), 0) << "the lines over a trace raised a validation error";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Rust's F12: 1920x1080 offscreen, full-frame camera, through FXAA or post alone, once a press; the window keeps its frame.
TEST(GoldenRender, F12RendersTheSceneOffscreenAtRustsSize)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("f12-golden");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path model = write_card_camera_model(dir.path());
    ScopedModelOverride card(model.string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    const std::filesystem::path shots = dir.path() / "screenshots";
    harness.renderer->setScreenshotDirectory(shots);
    harness.useForwardRaster();
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_EQ(harness.scene->getModelCount(), 1U) << "the card did not load";

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_EQ(before.size(), static_cast<size_t>(width) * height * 4U);
    ASSERT_NE(static_cast<uint64_t>(width) * 9U, static_cast<uint64_t>(height) * 16U)
      << "a 16:9 window cannot tell the shot's aspect from its own";

    Kataglyphis::TestSupport::ImGuiInputDriver input{ harness.window->get_window(),
        [&harness] { harness.render_frame(); } };
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
    for (const FxaaMode fxaa : { FxaaMode::Always, FxaaMode::Off }) {
        harness.settings.renderer.fxaaMode = fxaa;
        input.pressKey(GLFW_KEY_F12);
        // The editor reads the key in the first frame, the renderer may take the request in the next.
        harness.render_frame();
        harness.render_frame();
        EXPECT_FALSE(harness.renderer->isScreenshotPending())
          << "the frame the request reached did not render the shot";
    }
    harness.renderer->waitForScreenshots();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_FALSE(std::filesystem::exists(shots / "screenshot-002.png")) << "a press saved more than one shot";
    EXPECT_EQ(validation.errorCount(), 0) << "the shot logged an error";

    // The scene targets went back to the window's size, and nothing the shot drew stayed on screen.
    EXPECT_EQ(harness.renderer->outputExtent(), vk::Extent2D(width, height));
    EXPECT_EQ(harness.renderer->sceneExtent(), vk::Extent2D(width, height));
    const std::vector<uint8_t> after = harness.capture_frame(width, height);
    ASSERT_EQ(after.size(), before.size());
    size_t moved = 0;
    for (size_t i = 0; i < before.size(); ++i) {
        if (std::abs(static_cast<int>(after[i]) - static_cast<int>(before[i])) > 2) { ++moved; }
    }
    EXPECT_LE(moved, before.size() / 1000U) << moved << " channels changed across the shots";

    constexpr uint32_t kWidth = 1920;
    constexpr uint32_t kHeight = 1080;
    for (const char *name : { "screenshot-000.png", "screenshot-001.png" }) {
        const SavedPicture shot = read_png(shots / name);
        ASSERT_EQ(shot.width, kWidth) << name << " is missing, no PNG or of another size";
        ASSERT_EQ(shot.height, kHeight) << name;
        const auto pixel = [&shot](
                             uint32_t x, uint32_t y) { return &shot.rgba[(static_cast<size_t>(y) * kWidth + x) * 4U]; };
        size_t see_through = 0;
        for (size_t i = 3; i < shot.rgba.size(); i += 4U) {
            if (shot.rgba[i] != 255) { ++see_through; }
        }
        EXPECT_EQ(see_through, 0U) << name;
        EXPECT_TRUE(is_card_red(pixel(kWidth / 2U, kHeight / 2U))) << name << ": the card is off the shot's centre";
        // The square card as tall as the 0.4 rad lens makes it and as wide again: the shot's own 16:9 aspect.
        size_t rows = 0;
        for (uint32_t y = 0; y < kHeight; ++y) {
            if (is_card_red(pixel(kWidth / 2U, y))) { ++rows; }
        }
        size_t columns = 0;
        for (uint32_t x = 0; x < kWidth; ++x) {
            if (is_card_red(pixel(x, kHeight / 2U))) { ++columns; }
        }
        EXPECT_NEAR(static_cast<double>(rows) / kHeight, 2.0 / (20.0 * std::tan(0.2)), 0.02) << name;
        EXPECT_NEAR(static_cast<double>(columns), static_cast<double>(rows), 0.02 * static_cast<double>(rows))
          << name << ": the card is stretched, so the projection took another aspect than the shot's";
    }
}

// vulkan.hpp's enhanced reset() and end() asserted on a failure without exceptions, so the frame's own checks never ran.
TEST(Integration, AFrameWhoseCommandBufferFailsToResetBeginOrEndIsDroppedAndTheNextOneDraws)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    struct Case
    {
        const char *name;
        DispatchFault fault;
        FaultedBuffers buffers;
        const char *error;
    };
    // Out of memory is all these return; the frame's buffer is the first reset, begun and ended in the frame.
    const std::array<Case, 3> cases{ {
      { "reset", DispatchFault::Reset, FaultedBuffers::Any, "Failed to reset the frame's command buffer" },
      { "begin", DispatchFault::Begin, FaultedBuffers::ResetInScope, "Failed to begin the frame's command buffer" },
      { "end", DispatchFault::End, FaultedBuffers::ResetInScope, "Failed to end the frame's command buffer" },
    } };
    for (const Case &tested : cases) {
        SCOPED_TRACE(tested.name);
        const ScopedLogCapture capture;
        {
            const ScopedDispatchFault fault(tested.fault, 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, tested.buffers);
            harness.render_frame();
            EXPECT_GE(fault.calls(), 1) << "the frame never made the failing call";
        }
        EXPECT_EQ(capture.errorCount(tested.error), 1U) << "the frame's own error path did not run";
        EXPECT_FALSE(harness.renderer->hasFatalFrameError()) << "a dropped frame ended the run";
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<uint8_t> after = harness.capture_frame(width, height);
        ASSERT_EQ(after.size(), before.size()) << "no frame drew after the dropped one";
        EXPECT_NEAR(mean_luminance(after), mean_luminance(before), 20.0) << "the frames after the dropped one differ";
    }

    // The benchmark seam records image 0 the same way and reports the failure.
    for (const auto &[fault_at, buffers] : { std::pair{ DispatchFault::Reset, FaultedBuffers::Any },
           std::pair{ DispatchFault::End, FaultedBuffers::ResetInScope } }) {
        const ScopedDispatchFault fault(fault_at, 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, buffers);
        EXPECT_FALSE(harness.renderer->recordCommandsUnsubmittedForBenchmark());
        EXPECT_EQ(fault.calls(), 1);
    }
    EXPECT_TRUE(harness.renderer->recordCommandsUnsubmittedForBenchmark());
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_FALSE(harness.renderer->hasFatalFrameError());
}

// Each drop recreates the swapchain, so a fault that never passes ends the run at the limit; a frame that draws starts the count over.
TEST(Integration, ADroppedFrameStreakEndsTheRunAtTheLimitAndADrawnFrameStartsItOver)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    const int limit = static_cast<int>(Kataglyphis::VulkanRenderer::kMaxConsecutiveDroppedFrames);
    const ScopedLogCapture capture;
    // Every reset fails, so each frame drops; the drops in a row are what the limit counts.
    {
        const ScopedDispatchFault fault(DispatchFault::Reset, 0, VK_ERROR_OUT_OF_DEVICE_MEMORY, FaultedBuffers::Any);
        harness.render_frames(limit - 1);
        EXPECT_FALSE(harness.renderer->hasFatalFrameError()) << "the run ended one drop short of the limit";
    }
    // A frame that draws in between starts the count over.
    harness.render_frame();
    {
        const ScopedDispatchFault fault(DispatchFault::Reset, 0, VK_ERROR_OUT_OF_DEVICE_MEMORY, FaultedBuffers::Any);
        harness.render_frames(limit - 1);
        EXPECT_FALSE(harness.renderer->hasFatalFrameError()) << "a drawn frame did not start the count over";
    }
    {
        const ScopedDispatchFault fault(DispatchFault::Reset, 0, VK_ERROR_OUT_OF_DEVICE_MEMORY, FaultedBuffers::Any);
        harness.render_frame();
    }
    EXPECT_TRUE(harness.renderer->hasFatalFrameError()) << "the limit did not end the run";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(
      capture.errorCount("Failed to reset the frame's command buffer"), static_cast<std::size_t>(2 * limit - 1));
    EXPECT_EQ(capture.errorCount("frames in a row were dropped"), 1U);
}

// The enhanced acquire asserted on eErrorOutOfDateKHR, the result a resize returns and the frame recovers from.
TEST(Integration, AnOutOfDateAcquireRecreatesTheSwapchainAndTheNextFrameDraws)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    const ScopedLogCapture capture;
    {
        const ScopedDispatchFault fault(DispatchFault::Acquire, 1, VK_ERROR_OUT_OF_DATE_KHR);
        harness.render_frame();
        EXPECT_EQ(fault.calls(), 1);
    }
    const std::string message = "Swapchain out of date at acquire";
    const auto records = capture.records();
    EXPECT_EQ(std::count_if(records.begin(),
                records.end(),
                [&](const auto &record) { return record.text.find(message) != std::string::npos; }),
      1);
    EXPECT_EQ(capture.errorCount(message), 0U) << "a resize is no error";
    EXPECT_FALSE(harness.renderer->hasFatalFrameError());
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> after = harness.capture_frame(width, height);
    ASSERT_EQ(after.size(), before.size()) << "no frame drew after the recreation";
    EXPECT_NEAR(mean_luminance(after), mean_luminance(before), 20.0);
}

// The shot's enhanced end() asserted; returning, it left its capture recorded for a copy that never ran.
TEST(Integration, AScreenshotWhoseCommandBufferFailsToEndSavesNothingAndTheNextOneSaves)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("f12-fault");
    ASSERT_FALSE(dir.path().empty());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const std::filesystem::path shots = dir.path() / "screenshots";
    harness.renderer->setScreenshotDirectory(shots);
    harness.useForwardRaster();
    harness.render_frames(SETTLE_FRAMES);
    const auto saved = [&shots] {
        std::error_code ignored;
        return std::distance(
          std::filesystem::directory_iterator(shots, ignored), std::filesystem::directory_iterator{});
    };

    const ScopedLogCapture capture;
    {
        // The frame's own end comes first, the shot's second on the same reused buffers.
        const ScopedDispatchFault fault(
          DispatchFault::End, 2, VK_ERROR_OUT_OF_DEVICE_MEMORY, FaultedBuffers::ResetInScope);
        harness.settings.renderer.screenshot_requested = true;
        harness.render_frame();
        EXPECT_GE(fault.calls(), 2) << "the shot never ended its commands";
    }
    harness.renderer->waitForScreenshots();
    EXPECT_EQ(capture.errorCount("The screenshot did not render"), 1U);
    EXPECT_EQ(saved(), 0) << "a shot whose commands never ended was saved";
    EXPECT_FALSE(harness.renderer->isScreenshotCopyPending()) << "the failed shot kept a copy that never ran";
    EXPECT_FALSE(harness.renderer->hasFatalFrameError());

    harness.settings.renderer.screenshot_requested = true;
    harness.render_frame();
    harness.renderer->waitForScreenshots();
    EXPECT_EQ(saved(), 1) << "the shot after the failed one saved nothing";
    EXPECT_FALSE(harness.renderer->isScreenshotCopyPending());
    EXPECT_EQ(capture.errorCount("The screenshot did not render"), 1U);
}

// A single-use buffer that never ended was submitted anyway; one whose submit never finished must stay allocated.
TEST(Integration, ASingleUseSubmitThatFailsToEndOrFinishReportsItAndFreesOnlyWhatNeverRan)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    harness.render_frames(2);
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    const vk::Device logical = device->getLogicalDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
    auto [pool_result, pool] = logical.createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);
    namespace single_use = Kataglyphis::VulkanRendererInternals::CommandBufferManager;

    {
        const ScopedLogCapture capture;
        const Kataglyphis::TestSupport::ScopedFreedCommandBuffers freed;
        vk::CommandBuffer commands = single_use::beginCommandBuffer(logical, pool.get());
        ASSERT_TRUE(commands);
        const std::uint64_t submits_before = single_use::singleUseSubmitCount();
        {
            const ScopedDispatchFault fault(DispatchFault::End, 1, VK_ERROR_OUT_OF_DEVICE_MEMORY);
            EXPECT_FALSE(
              single_use::endAndSubmitCommandBuffer(logical, pool.get(), device->getGraphicsQueue(), commands));
        }
        EXPECT_FALSE(commands) << "the caller still holds the freed buffer";
        EXPECT_EQ(freed.freed(), 1) << "the buffer that never ended was not freed";
        EXPECT_EQ(single_use::singleUseSubmitCount(), submits_before) << "a buffer that never ended was submitted";
        EXPECT_EQ(capture.errorCount("Failed to end command buffer"), 1U);
    }
    {
        const ScopedLogCapture capture;
        const Kataglyphis::TestSupport::ScopedFreedCommandBuffers freed;
        vk::CommandBuffer commands = single_use::beginCommandBuffer(logical, pool.get());
        ASSERT_TRUE(commands);
        {
            // No fence, so the submit falls back to the queue's idle wait, which fails as on a lost device.
            const ScopedDispatchFault no_fence(DispatchFault::CreateFence, 1, VK_ERROR_OUT_OF_DEVICE_MEMORY);
            const ScopedDispatchFault queue_idle(DispatchFault::QueueIdle, 1, VK_ERROR_DEVICE_LOST);
            EXPECT_FALSE(
              single_use::endAndSubmitCommandBuffer(logical, pool.get(), device->getGraphicsQueue(), commands));
            EXPECT_EQ(queue_idle.calls(), 1) << "the submit without a fence did not wait on the queue";
        }
        EXPECT_FALSE(commands);
        EXPECT_EQ(freed.freed(), 0) << "a buffer the queue may still run was freed";
        EXPECT_EQ(capture.errorCount("The submit never finished"), 1U);
    }
    // The device is live, so the submit did finish; the pool frees the buffer it kept.
    ASSERT_EQ(Kataglyphis::waitDeviceIdle(logical), vk::Result::eSuccess);
    harness.render_frame();
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The enhanced idle wait asserted on a lost device, so waitForDeviceIdleOrEndRun could never end the run.
TEST(Integration, AnIdleWaitOnALostDeviceEndsTheRunInsteadOfAborting)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    harness.render_frames(2);
    const ScopedLogCapture capture;
    {
        const ScopedDispatchFault fault(DispatchFault::DeviceIdle, 1, VK_ERROR_DEVICE_LOST);
        EXPECT_FALSE(harness.renderer->removeRenderStage("post"));
        EXPECT_EQ(fault.calls(), 1);
    }
    EXPECT_EQ(capture.errorCount("Failed to wait for the device before removing a render stage!"), 1U);
    EXPECT_TRUE(harness.renderer->hasDeviceLost());
    EXPECT_TRUE(harness.renderer->hasFatalFrameError());
    const std::vector<std::string> stages = harness.renderer->renderStageRegistry().names();
    EXPECT_NE(std::find(stages.begin(), stages.end(), "post"), stages.end()) << "a stage was removed on a lost device";
}

// The enhanced getFenceStatus asserted on a lost device; a poll that fails must release nothing a frame may still read.
TEST(Integration, AFencePollThatFailsReleasesNothingEarlyAndTheFramesGoOn)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    // SSAO's prepass depth retires behind the frames in flight when SSAO turns off, and the next frame polls them.
    renderer_vars.ssao_strength = 0.5F;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_EQ(harness.renderer->retiredSceneResourceCount(), 0U);
    const ScopedLogCapture capture;
    renderer_vars.ssao_strength = 0.0F;
    {
        const ScopedDispatchFault fault(DispatchFault::FenceStatus, 0, VK_ERROR_DEVICE_LOST);
        harness.render_frame();
        EXPECT_GE(fault.calls(), 1) << "the frame polled no fence";
    }
    EXPECT_GE(harness.renderer->retiredSceneResourceCount(), 1U) << "a failed poll released a depth a frame may read";
    harness.render_frames(Kataglyphis::MAX_FRAME_DRAWS);
    EXPECT_EQ(harness.renderer->retiredSceneResourceCount(), 0U) << "the depth outlived the frames that read it";
    EXPECT_FALSE(harness.renderer->hasFatalFrameError());
    EXPECT_FALSE(harness.renderer->hasDeviceLost()) << "a failed poll alone declared the device lost";
    EXPECT_EQ(capture.errorCount(""), 0U);
}

// The frames in flight share the pyramid and the lists, and each pass has its depth read in the middle.
TEST(GoldenRender, OcclusionCulledFramesAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.occlusion_culling_enabled = true;
    const Kataglyphis::TestSupport::ScopedTempDir shots("culling-hazards");
    ASSERT_FALSE(shots.path().empty());
    harness.renderer->setScreenshotDirectory(shots.path());
    // From the first frame: the layer reports one message id ten times, then goes quiet, so warmup would spend them.
    ScopedValidationErrorCounter validation_errors;
    const auto draw_still_and_sliding = [&] {
        auto &scene_vars = harness.settings.scene;
        harness.render_frames(SETTLE_FRAMES);
        scene_vars.model_transform_changed = true;
        for (int step = 0; step < SETTLE_FRAMES; ++step) {
            scene_vars.model_position[0] += 0.01F;
            harness.render_frame();
        }
        scene_vars.model_transform_changed = false;
    };
    draw_still_and_sliding();
    // Four samples: the pyramid reads them all, and the second half draws on into them and resolves.
    renderer_vars.msaaMode = MsaaMode::Four;
    draw_still_and_sliding();
    EXPECT_FALSE(harness.renderer->forwardDepthWasResolved());
    // The clouds and the resolves read the depth right after the second half drew into it.
    harness.settings.scene.clouds_enabled = true;
    renderer_vars.temporal_aa = true;
    draw_still_and_sliding();
    EXPECT_TRUE(harness.renderer->forwardDepthWasResolved());
    EXPECT_GT(harness.feedback.visibility.occlusion_considered, 0U) << "nothing was culled at four samples";
    // SSAO's prepass culls by one sample a pixel and the forward pass by four: two pyramids and two late lists a frame.
    renderer_vars.ssao_strength = 0.7F;
    draw_still_and_sliding();
    renderer_vars.ssao_strength = 0.0F;
    renderer_vars.msaaMode = MsaaMode::Off;
    draw_still_and_sliding();
    renderer_vars.ssao_strength = 0.7F;
    draw_still_and_sliding();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    draw_still_and_sliding();
    // A new scene copies its geometry while the frames in flight still draw the last one's.
    ASSERT_TRUE(harness.renderer->addModel(UV_TRANSFORM_MODEL, panel_free_card_placement()).has_value());
    draw_still_and_sliding();
    renderer_vars.screenshot_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    harness.renderer->waitForScreenshots();
    harness.renderer->recreateSwapChain();
    draw_still_and_sliding();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_GT(harness.feedback.visibility.occlusion_considered, 0U) << "nothing was culled on the GPU";

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "synchronization validation logged an error - a barrier of OcclusionCuller.cpp or HiZPyramid.cpp, or the one "
         "between the two halves of a raster pass, is gone";
}
