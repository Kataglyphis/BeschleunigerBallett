#pragma once

// The goldens' engine harness: it imports the engine, so it is a file's last include (gpu-golden-testing.md).

#include "EngineFrame.hpp"
#include "EngineLoadWait.hpp"
#include "GltfVariant.hpp"
#include "GoldenMetrics.hpp"
#include "GpuTestGuard.hpp"
#include "RepoFiles.hpp"
#include "ScopedEnvVar.hpp"
#include "ScopedTempDir.hpp"
#include "ScopedValidationErrorCounter.hpp"
#include "common/GuiModelTransform.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/SceneUboMarshal.hpp"
#include "common/host_device_shared_vars.hpp"
#include "environment.hpp"
#include "renderer/Particles.hpp"
#include "scene/TextureFit.hpp"
#include "scene/sky_box/AnalyticSky.hpp"
#include "scene/sky_box/CloudAmbient.hpp"
#include "scene/sky_box/CubemapFaces.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <gtest/gtest.h>
#include <iostream>
#include <vulkan/vulkan.hpp>
#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <stb_image.h>
#include <stb_image_write.h>

import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.cascaded_shadow_map;
import kataglyphis.vulkan.gpu_timing;
import kataglyphis.vulkan.gui;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.render_stage_registry;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.scene_config;
import kataglyphis.vulkan.window;

namespace Kataglyphis::TestSupport::GoldenRender {

using Kataglyphis::VulkanRendererInternals::FrontendShared::GpuTimedPass;
using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MsaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
using Kataglyphis::Test::GoldenMetrics::Crop;
using Kataglyphis::Test::GoldenMetrics::GroundPixel;
using Kataglyphis::Test::GoldenMetrics::GroundRect;
using Kataglyphis::Test::GoldenMetrics::GroundShadowPrediction;
using Kataglyphis::Test::GoldenMetrics::predict_ground_shadow;
using Kataglyphis::Test::GoldenMetrics::WorldBox;
using Kataglyphis::Test::GoldenMetrics::detail_fraction;
using Kataglyphis::Test::GoldenMetrics::distinct_luminance_buckets;
using Kataglyphis::Test::GoldenMetrics::fraction_above;
using Kataglyphis::Test::GoldenMetrics::frame_structure;
using Kataglyphis::Test::GoldenMetrics::FrameStructure;
using Kataglyphis::Test::GoldenMetrics::kFrameMinBuckets;
using Kataglyphis::Test::GoldenMetrics::kFrameMinLitFraction;
using Kataglyphis::Test::GoldenMetrics::kFrameMinStddev;
using Kataglyphis::Test::GoldenMetrics::luminance_of;
using Kataglyphis::Test::GoldenMetrics::luminance_stddev;
using Kataglyphis::Test::GoldenMetrics::mean_luminance;
using Kataglyphis::Test::GoldenMetrics::mean_luminance_in_crop;
using Kataglyphis::Test::GoldenMetrics::mean_luminance_in_square;
using Kataglyphis::Test::GoldenMetrics::panel_free_crop;
using Kataglyphis::Test::GoldenMetrics::swung_fraction;

constexpr int WINDOW_WIDTH = 1200;
constexpr int WINDOW_HEIGHT = 768;
// Lets the scene, GUI layout and per-image resources settle before the first capture.
constexpr int WARMUP_FRAMES = 5;
// Frames rendered after a settings change before capturing it.
constexpr int SETTLE_FRAMES = 3;

using Kataglyphis::TestSupport::GltfVariant;
using Kataglyphis::TestSupport::ScopedEnvVar;
using Kataglyphis::TestSupport::ScopedValidationErrorCounter;

// Pick a scene for what it measures: the debug skeleton's thin bones leave most PCF taps unoccluded.
class ScopedModelOverride
{
  public:
    explicit ScopedModelOverride(const char *relative_path) : env_("KATAGLYPHIS_MODEL_OVERRIDE", relative_path) {}

  private:
    ScopedEnvVar env_;
};

// The layer reads them at instance creation, so one harness gets sync validation whatever the lane's settings say.
struct ScopedSyncValidation
{
    ScopedEnvVar sync{ "VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "1" };
    // Both extras default off and hide a whole class: a load op after another pass's store, and a shader's reads.
    ScopedEnvVar load_ops{ "VK_KHRONOS_VALIDATION_SYNCVAL_LOAD_OP_AFTER_STORE_OP_VALIDATION", "1" };
    ScopedEnvVar shader_reads{ "VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC", "1" };
};

// The goldens were calibrated on the Debug app's scene and framing, so the harness pins both, whatever the build type.
constexpr const char *GOLDEN_SCENE_MODEL = "Models/Dinosaurs/dinosaurs.obj";

inline void frame_golden_view(Camera &camera)
{
    camera.set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    camera.set_orientation(-90.0F, -10.0F);
    camera.set_near_plane(0.1F);
    camera.set_far_plane(150.0F);
    camera.set_fov(45.0F);
}

// Declared in App::run's order, so the default destruction tears down as App::run does.
struct EngineHarness
{
    // Only when the test picked no scene of its own; ScopedModelOverride clears the variable on exit.
    std::optional<ScopedModelOverride> golden_scene;
    // App-owned in App::run: tests drive the settings and read the feedback as the editor does.
    Kataglyphis::RenderSettings settings;
    Kataglyphis::RendererFeedback feedback;
    std::unique_ptr<Kataglyphis::Frontend::Window> window;
    std::unique_ptr<Kataglyphis::Scene> scene;
    std::unique_ptr<Kataglyphis::Frontend::GUI> gui;
    std::unique_ptr<Camera> camera;
    std::unique_ptr<Kataglyphis::VulkanRenderer> renderer;

    EngineHarness()
      : window(std::make_unique<Kataglyphis::Frontend::Window>(WINDOW_WIDTH, WINDOW_HEIGHT)),
        scene(std::make_unique<Kataglyphis::Scene>()),
        gui(std::make_unique<Kataglyphis::Frontend::GUI>(window.get(), settings, feedback)),
        camera(std::make_unique<Camera>())
    {
        if (!antfrastructure::environment::flag("KATAGLYPHIS_MODEL_OVERRIDE")) {
            golden_scene.emplace(GOLDEN_SCENE_MODEL);
        }
        frame_golden_view(*camera);
        // Every load starts at its start view, so an unframed scene returns to the golden view, not the build's own.
        camera->set_fixed_pose(camera->pose(camera->fixed_pose().shadowDistance));
        // The goldens frame the whole image; the docked editor would shrink the scene into its viewport.
        gui->setOverlayVisible(false);
        // The goldens grade pixels FXAA would move; FxaaSmoothsTheRasterStaircaseAndLeavesFlatRegionsAlone turns it on.
        settings.renderer.fxaaMode = FxaaMode::Off;
        // A mean over the last frames would hide which one drew what; the TemporalAa goldens turn it on.
        settings.renderer.temporal_aa = false;
        // Frames unpaced by the display, as before; VsyncTogglesBetweenFifoAndAnUncappedMode turns VSync on.
        settings.renderer.vsync = false;
        // The goldens grade the frame as before the post chain: manual exposure at 0 EV multiplies by exactly 1.
        settings.renderer.exposure_ev = 0.0F;
        settings.renderer.auto_exposure = false;
        // Bloom adds a glow the goldens predate; BloomSpreadsABrightCardsEnergyAndConservesIt turns it on.
        settings.renderer.bloom_strength = 0.0F;
        // The goldens predate SSAO; SsaoDarkensTheAmbientLightAndNeverTheDirectLight turns it on.
        settings.renderer.ssao_strength = 0.0F;
        // The goldens predate the sun's size; AShadowsEdgeSpreadsOverTheSunsDiskInEveryMode gives it one.
        settings.scene.directional_light_angular_size = 0.0F;
        // Its bake arrives whenever its thread is done.
        settings.scene.sky_visibility_enabled = false;
        // The goldens grade exact display bytes; DitherBreaksAGradientsBandsAndKeepsItsMean turns the dither on.
        settings.renderer.dither = false;
        renderer =
          std::make_unique<Kataglyphis::VulkanRenderer>(window.get(), scene.get(), camera.get(), settings, feedback);
        Kataglyphis::TestSupport::attachEditor(*gui, *renderer);
        // The startup scene lands before a test places the camera, since a landing load reframes it.
        wait_for_model();
    }

    EngineHarness(const EngineHarness &) = delete;
    EngineHarness &operator=(const EngineHarness &) = delete;

    // One iteration of the App::run frame loop (App.cpp) minus camera input.
    void render_frame()
    {
        glfwPollEvents();
        Kataglyphis::TestSupport::renderEditorFrame(*gui, *renderer, scene.get(), camera.get(), settings, feedback);
    }

    /// Pumps frames until the asynchronously parsed model is in the scene.
    void wait_for_model()
    {
        Kataglyphis::TestSupport::waitForModelLoad(renderer.get(), [this] { render_frame(); });
    }

    // A library pick among the frames loads on the worker, so the frames end once it is in.
    void render_frames(int count)
    {
        wait_for_model();
        for (int frame = 0; frame < count; ++frame) { render_frame(); }
        wait_for_model();
    }

    // Settles the scene as render_frames does, but only the first frame traces paths.
    void settle_path_traced(int count)
    {
        settings.renderer.pathTracingTargetSamples = settings.renderer.pathTracingSamplesPerPixel;
        render_frames(count);
        settings.renderer.pathTracingTargetSamples = 0;
    }

    // The next frame draws at the new size, unless the window system refuses it.
    void resize_window(int width, int height) { glfwSetWindowSize(window->get_window(), width, height); }

    // takeCapturedFrame fence-syncs the readback.
    std::vector<uint8_t> capture_frame(uint32_t &width, uint32_t &height)
    {
        renderer->requestFrameCapture();
        render_frame();
        return renderer->takeCapturedFrame(width, height);
    }

    // Linear RGBA radiance as post read it, before the tonemap compresses what a bound has to tell apart.
    std::vector<float> capture_hdr_frame(uint32_t &width, uint32_t &height)
    {
        renderer->requestHdrCapture();
        render_frame();
        const std::vector<uint8_t> raw = renderer->takeCapturedHdrFrame(width, height);
        std::vector<float> rgba(raw.size() / 2U);
        for (size_t i = 0; i < rgba.size(); ++i) {
            const auto half = static_cast<uint16_t>(raw[2U * i] | (raw[2U * i + 1U] << 8U));
            rgba[i] = glm::unpackHalf1x16(half);
        }
        return rgba;
    }

    // The half-resolution bloom post added, linear RGBA, at the bloom's own extent.
    std::vector<float> capture_bloom_frame(uint32_t &width, uint32_t &height)
    {
        renderer->requestBloomCapture();
        render_frame();
        const std::vector<uint8_t> raw = renderer->takeCapturedBloomFrame(width, height);
        std::vector<float> rgba(raw.size() / 2U);
        for (size_t i = 0; i < rgba.size(); ++i) {
            const auto half = static_cast<uint16_t>(raw[2U * i] | (raw[2U * i + 1U] << 8U));
            rgba[i] = glm::unpackHalf1x16(half);
        }
        return rgba;
    }

    [[nodiscard]] bool supportsFrameCapture() const { return renderer->supportsFrameCapture(); }

    GUIRendererSharedVars &useForwardRaster()
    {
        auto &renderer_vars = settings.renderer;
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = false;
        renderer_vars.rasterizationMode = RasterizationMode::Forward;
        return renderer_vars;
    }

    // Members go in reverse declaration order, the renderer first, as App::run's locals do.
    ~EngineHarness() = default;
};

// A solid box floating over a ground plane, built for shadow measurement.
constexpr const char *SHADOW_RIG_MODEL = "Models/ShadowTest/shadow_rig.obj";
// One mesh with two primitives, which must load as two meshes.
constexpr const char *TWO_PRIMITIVE_MODEL = "Models/GltfTest/two_primitives.gltf";
constexpr const char *MASK_CARD_MODEL = "Models/GltfTest/mask_card.gltf";
constexpr const char *UV_TRANSFORM_MODEL = "Models/GltfTest/uv_transform_card.gltf";
// Near-black base colour, emissiveFactor (1,1,1) - glows regardless of light.
constexpr const char *EMISSIVE_CARD_MODEL = "Models/GltfTest/emissive_card.gltf";
// emissive_strength 4.0 overflows an 8-bit UNORM G-buffer channel.
constexpr const char *EMISSIVE_STRENGTH_CARD_MODEL = "Models/GltfTest/emissive_strength_card.gltf";
// One metallic-roughness texel (0, 0, 0): roughness and metallic both 0 whatever their factors.
constexpr const char *ZERO_ROUGHNESS_PNG =
  "data:image/png;base64,"
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNgYGAAAAAEAAH2FzhVAAAAAElFTkSuQmCC";

// "light" is run-riscv64-tests.sh's QEMU frame budget; docs/source/gpu-golden-testing.md § The riscv64 light variant.
inline bool path_traced_light()
{
    std::string variant = antfrastructure::environment::variable("KATAGLYPHIS_PT_GOLDEN_VARIANT").value_or("");
    if (variant.empty()) { variant = "full"; }
    EXPECT_TRUE(variant == "full" || variant == "light")
      << "KATAGLYPHIS_PT_GOLDEN_VARIANT='" << variant << "' is neither 'full' nor 'light'";
    return variant == "light";
}

inline int path_traced_history(int full_frames, int light_frames)
{
    const bool light = path_traced_light();
    const int frames = light ? light_frames : full_frames;
    GTEST_LOG_(INFO) << "path-traced variant: " << (light ? "light" : "full") << ", " << frames
                     << "-frame history (full " << full_frames << ", light " << light_frames << ")";
    return frames;
}

// What a pixel gets from each of those frames.
inline int path_traced_samples(int full_samples, int light_samples)
{
    const int samples = path_traced_light() ? light_samples : full_samples;
    GTEST_LOG_(INFO) << "path-traced samples a frame: " << samples << " (full " << full_samples << ", light "
                     << light_samples << ")";
    return samples;
}

// Under QEMU each warmup and settle frame of the add-a-model goldens is a path-traced frame too; "light" trims them.
struct PathTracedSettle
{
    int warmup;
    int settle;
};

inline PathTracedSettle path_traced_settle(PathTracedSettle light)
{
    const PathTracedSettle frames = path_traced_light() ? light : PathTracedSettle{ WARMUP_FRAMES, SETTLE_FRAMES };
    GTEST_LOG_(INFO) << "path-traced warmup " << frames.warmup << ", settle " << frames.settle << " (full "
                     << WARMUP_FRAMES << " and " << SETTLE_FRAMES << ", light " << light.warmup << " and "
                     << light.settle << ")";
    return frames;
}

// A fixture resolved like any model, copied privately with an edit; keep the handle until the model has loaded.
inline std::optional<GltfVariant>
  write_gltf_variant(const char *fixture, const char *file_name, const std::function<void(nlohmann::json &)> &edit)
{ return GltfVariant::create(sceneConfig::resolveModelPath(fixture), file_name, edit); }

// A picture the renderer saved, as RGBA8; empty where there is none.
struct SavedPicture
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

inline SavedPicture read_png(const std::filesystem::path &path)
{
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *png = stbi_load(path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
    if (png == nullptr) { return {}; }
    SavedPicture picture{ static_cast<uint32_t>(width), static_cast<uint32_t>(height), {} };
    picture.rgba.assign(png, png + static_cast<size_t>(picture.width) * picture.height * 4U);
    stbi_image_free(png);
    return picture;
}

// Largest per-channel difference of one pixel between two RGBA8 captures.
inline int channel_delta(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, size_t pixel)
{
    int delta = 0;
    for (size_t c = 0; c < 3U; ++c) {
        delta = std::max(delta, std::abs(static_cast<int>(a[pixel * 4U + c]) - static_cast<int>(b[pixel * 4U + c])));
    }
    return delta;
}

// sky.slang's disabled sky, linear (0, 0, 0.5) on screen, as the UNORM swapchain stores it.
inline bool is_disabled_sky(const std::vector<uint8_t> &rgba, size_t pixel)
{
    const size_t base = pixel * 4U;
    return rgba[base] <= 2U && rgba[base + 1U] <= 2U && std::abs(static_cast<int>(rgba[base + 2U]) - 188) <= 2;
}

// Half extents are Scale x 10 in volumetric_clouds.slang, so a test names the box it wants and the density.
inline void place_cloud_box(GUISceneSharedVars &vars, glm::vec3 centre, glm::vec3 half_extents, float density)
{
    vars.cloud_density_multiplier = density;
    for (int axis = 0; axis < 3; ++axis) {
        vars.cloud_mesh_offset[axis] = centre[axis];
        vars.cloud_mesh_scale[axis] = half_extents[axis] / 10.0F;
    }
}

// Pixels whose 3x3 neighbourhood is all `mask`, so an edge a traced pass samples differently drops out.
inline std::vector<bool> eroded(const std::vector<bool> &mask, uint32_t w, uint32_t h)
{
    std::vector<bool> result(mask.size(), false);
    for (uint32_t y = 1; y + 1U < h; ++y) {
        for (uint32_t x = 1; x + 1U < w; ++x) {
            bool all = true;
            for (int dy = -1; dy <= 1 && all; ++dy) {
                for (int dx = -1; dx <= 1 && all; ++dx) {
                    all = mask[static_cast<size_t>(static_cast<int>(y) + dy) * w
                               + static_cast<size_t>(static_cast<int>(x) + dx)];
                }
            }
            result[static_cast<size_t>(y) * w + x] = all;
        }
    }
    return result;
}

// KATAGLYPHIS_CLOUDS_DUMP=<prefix> writes <prefix>-<name>.png, for looking at what a cloud golden measured.
inline void dump_cloud_frame(const std::string &name, const std::vector<uint8_t> &rgba, uint32_t w, uint32_t h)
{
    const std::string prefix = antfrastructure::environment::variable("KATAGLYPHIS_CLOUDS_DUMP").value_or("");
    if (prefix.empty() || rgba.empty()) { return; }
    stbi_write_png((prefix + "-" + name + ".png").c_str(),
      static_cast<int>(w),
      static_cast<int>(h),
      4,
      rgba.data(),
      static_cast<int>(w) * 4);
}

// Mean red, green or blue radiance of an RGBA float capture over a square around (cx, cy).
inline double mean_hdr_in_square(const std::vector<float> &rgba, uint32_t w, uint32_t cx, uint32_t cy, uint32_t half)
{
    double sum = 0.0;
    size_t count = 0;
    for (uint32_t y = cy - half; y < cy + half; ++y) {
        for (uint32_t x = cx - half; x < cx + half; ++x) {
            const size_t base = (static_cast<size_t>(y) * w + x) * 4U;
            sum += static_cast<double>(rgba[base] + rgba[base + 1U] + rgba[base + 2U]) / 3.0;
            ++count;
        }
    }
    return count > 0U ? sum / static_cast<double>(count) : 0.0;
}

// Mean linear radiance of each channel of an RGBA float capture over a square around (cx, cy).
inline glm::dvec4
  mean_hdr_rgba_in_square(const std::vector<float> &rgba, uint32_t w, uint32_t cx, uint32_t cy, uint32_t half)
{
    glm::dvec4 sum(0.0);
    size_t count = 0;
    for (uint32_t y = cy - half; y < cy + half; ++y) {
        for (uint32_t x = cx - half; x < cx + half; ++x) {
            const size_t base = (static_cast<size_t>(y) * w + x) * 4U;
            sum += glm::dvec4(rgba[base], rgba[base + 1U], rgba[base + 2U], rgba[base + 3U]);
            ++count;
        }
    }
    return count > 0U ? sum / static_cast<double>(count) : sum;
}

// Pixel column of world-space x on a camera looking along -Z (or +Z, mirrored) from `distance`, at the golden fov.
inline uint32_t card_column(float world_x, float distance, uint32_t width, uint32_t height)
{
    const float half_width =
      distance * std::tan(glm::radians(45.0F) * 0.5F) * static_cast<float>(width) / static_cast<float>(height);
    return static_cast<uint32_t>((0.5F + 0.5F * world_x / half_width) * static_cast<float>(width));
}

// Models/ShadowTest/shadow_rig.obj at the identity transform.
constexpr GroundRect SHADOW_RIG_GROUND{ 0.0F, -30.0F, 30.0F, -30.0F, 30.0F };
constexpr WorldBox SHADOW_RIG_SLAB{ glm::vec3(-22.0F, 8.0F, -10.0F), glm::vec3(22.0F, 10.0F, 2.0F) };

// Ground pixels whose whole (2 band + 1)^2 window the prediction calls shadowed: no PCF texel or edge reaches them.
inline std::vector<bool> shadow_core(const std::vector<GroundPixel> &predicted, uint32_t w, uint32_t h, uint32_t band)
{
    const size_t stride = static_cast<size_t>(w) + 1U;
    std::vector<uint32_t> sum(stride * (h + 1U), 0U);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const size_t at = (static_cast<size_t>(y) + 1U) * stride + x + 1U;
            const uint32_t hit = predicted[static_cast<size_t>(y) * w + x] == GroundPixel::Shadowed ? 1U : 0U;
            sum[at] = hit + sum[at - 1U] + sum[at - stride] - sum[at - stride - 1U];
        }
    }
    std::vector<bool> core(predicted.size(), false);
    const auto area = (2U * band + 1U) * (2U * band + 1U);
    for (uint32_t y = band; y + band < h; ++y) {
        for (uint32_t x = band; x + band < w; ++x) {
            const size_t x0 = x - band;
            const size_t y0 = y - band;
            const size_t x1 = static_cast<size_t>(x) + band + 1U;
            const size_t y1 = static_cast<size_t>(y) + band + 1U;
            core[static_cast<size_t>(y) * w + x] =
              sum[y1 * stride + x1] - sum[y0 * stride + x1] - sum[y1 * stride + x0] + sum[y0 * stride + x0] == area;
        }
    }
    return core;
}

// The renderer's own camera matrices (VulkanRenderer::updateUniforms), so a predicted pixel is the rendered one.
inline glm::mat4 harness_view_projection(EngineHarness &harness, uint32_t width, uint32_t height)
{
    const auto &viewport = harness.settings.renderer.scene_viewport;
    const Kataglyphis::ViewportFraction rect =
      Kataglyphis::sanitizeViewportFraction(viewport.x0, viewport.y0, viewport.x1, viewport.y1);
    Camera &camera = *harness.camera;
    const glm::mat4 projection = Kataglyphis::makeViewportRemap(rect)
                                 * Kataglyphis::makeVulkanProjection(camera.get_fov(),
                                   Kataglyphis::viewportAspectRatio(width, height, rect),
                                   camera.get_near_plane(),
                                   camera.get_far_plane());
    return projection * camera.calculate_viewmatrix();
}

inline glm::mat4 harness_inverse_view_projection(EngineHarness &harness, uint32_t width, uint32_t height)
{ return glm::inverse(harness_view_projection(harness, width, height)); }

// A card in front of the golden view; the variable x_name, MASK_Y, MASK_Z and MASK_SCALE tune it without a rebuild.
inline glm::mat4 card_placement(const char *x_name, float x, float turn_degrees = 0.0F)
{
    const auto knob = [](const char *name, float fallback) {
        const auto value = antfrastructure::environment::variable(name);
        return value ? std::strtof(value->c_str(), nullptr) : fallback;
    };
    return glm::translate(glm::mat4(1.0F), glm::vec3(knob(x_name, x), knob("MASK_Y", 4.0F), knob("MASK_Z", 15.0F)))
           * glm::rotate(glm::mat4(1.0F), glm::radians(turn_degrees), glm::vec3(0.0F, 1.0F, 0.0F))
           * glm::scale(glm::mat4(1.0F), glm::vec3(knob("MASK_SCALE", 2.0F)));
}

// x = 5 frames the card at 78-92% of the width, inside card_crop; the mask cards' 2.5 straddles the panel edge.
inline glm::mat4 panel_free_card_placement() { return card_placement("CARD_X", 5.0F); }

// The inside of the card panel_free_card_placement frames, so a mean measures the card and not the sky around it.
inline Crop panel_free_card_box(uint32_t w, uint32_t h)
{ return Crop{ (w * 80U) / 100U, (w * 90U) / 100U, (h * 42U) / 100U, (h * 58U) / 100U }; }

// The glTF node that makes the fixtures' card, a unit square facing +z, a parallelogram with the sides `u` and `v`.
inline nlohmann::json card_node(const glm::vec3 &centre, const glm::vec3 &u, const glm::vec3 &v)
{
    const glm::vec3 n = glm::normalize(glm::cross(u, v));
    return { { "matrix",
      { u.x, u.y, u.z, 0.0, v.x, v.y, v.z, 0.0, n.x, n.y, n.z, 0.0, centre.x, centre.y, centre.z, 1.0 } } };
}

// One colour from both sides, whatever lights it, and glass below alpha 1; its file must name KHR_materials_unlit.
inline nlohmann::json unlit_material(const glm::dvec4 &color)
{
    nlohmann::json material;
    material["pbrMetallicRoughness"]["baseColorFactor"] = { color.r, color.g, color.b, color.a };
    material["doubleSided"] = true;
    if (color.a < 1.0) { material["alphaMode"] = "BLEND"; }
    material["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
    return material;
}

// The emissive card's quad as one glTF node per entry, each with its own material and so its own mesh.
inline void make_card_scene(nlohmann::json &gltf,
  const std::vector<nlohmann::json> &materials,
  const std::vector<std::pair<size_t, nlohmann::json>> &nodes)
{
    const nlohmann::json primitive = gltf["meshes"][0]["primitives"][0];
    gltf["materials"] = materials;
    gltf["meshes"] = nlohmann::json::array();
    for (size_t m = 0; m < materials.size(); ++m) {
        nlohmann::json mesh_primitive = primitive;
        mesh_primitive["material"] = m;
        gltf["meshes"].push_back({ { "primitives", nlohmann::json::array({ mesh_primitive }) } });
    }
    gltf["nodes"] = nlohmann::json::array();
    gltf["scenes"][0]["nodes"] = nlohmann::json::array();
    for (const auto &[mesh, transform] : nodes) {
        nlohmann::json node = transform;
        node["mesh"] = mesh;
        gltf["scenes"][0]["nodes"].push_back(gltf["nodes"].size());
        gltf["nodes"].push_back(node);
    }
}

inline nlohmann::json upright_card(const glm::vec3 &centre, float side)
{ return card_node(centre, glm::vec3(side, 0.0F, 0.0F), glm::vec3(0.0F, side, 0.0F)); }

// More than the swapchain's images, whose newest finished frame the counts come from.
constexpr int COUNTED_FRAMES = 8;

struct RasterPath
{
    const char *name;
    RasterizationMode mode;
    float ssao;
    MsaaMode msaa;
};
inline constexpr std::array<RasterPath, 5> RASTER_PATHS = { {
  { "forward", RasterizationMode::Forward, 0.0F, MsaaMode::Off },
  { "forward over SSAO's prepass", RasterizationMode::Forward, 0.7F, MsaaMode::Off },
  { "forward at four samples", RasterizationMode::Forward, 0.0F, MsaaMode::Four },
  { "forward at four samples with SSAO", RasterizationMode::Forward, 0.7F, MsaaMode::Four },
  { "deferred", RasterizationMode::Deferred, 0.0F, MsaaMode::Off },
} };

inline void draw_by(EngineHarness &harness, const RasterPath &path)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = path.mode;
    renderer_vars.ssao_strength = path.ssao;
    renderer_vars.msaaMode = path.msaa;
}

// The pixels that differ at all; every one where there is nothing to compare.
inline std::size_t pixels_apart(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    if (a.empty() || a.size() != b.size()) { return std::max<std::size_t>(a.size(), 1U); }
    std::size_t apart = 0;
    for (std::size_t pixel = 0; pixel < a.size() / 4U; ++pixel) {
        if (channel_delta(a, b, pixel) != 0) { ++apart; }
    }
    return apart;
}

inline std::vector<uint8_t> frame_of(EngineHarness &harness)
{
    uint32_t width = 0;
    uint32_t height = 0;
    return harness.capture_frame(width, height);
}

inline std::string base64(std::span<const std::byte> bytes)
{
    constexpr std::string_view DIGITS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (std::size_t first = 0; first < bytes.size(); first += 3U) {
        uint32_t three = 0;
        for (std::size_t i = 0; i < 3U; ++i) {
            const std::byte next = first + i < bytes.size() ? bytes[first + i] : std::byte{ 0 };
            three = (three << 8U) | std::to_integer<uint32_t>(next);
        }
        for (std::size_t digit = 0; digit < 4U; ++digit) {
            const bool written = first + digit <= bytes.size();
            text += written ? DIGITS[(three >> (18U - 6U * digit)) & 63U] : '=';
        }
    }
    return text;
}

// The display byte post writes for an HDR radiance: ACES, then sRGB, as aces.slang and post.slang encode it.
inline int displayed_byte(float radiance)
{
    const float x = std::max(radiance, 0.0F);
    const float tonemapped = std::clamp((x * (2.51F * x + 0.03F)) / (x * (2.43F * x + 0.59F) + 0.14F), 0.0F, 1.0F);
    const float encoded =
      tonemapped <= 0.0031308F ? tonemapped * 12.92F : 1.055F * std::pow(tonemapped, 1.0F / 2.4F) - 0.055F;
    return static_cast<int>(std::lround(encoded * 255.0F));
}

// displayed_byte undone: the radiance the sky and its bake take from a skybox texel of this level.
inline float radiance_of_photo(int level)
{
    const float y = std::pow((static_cast<float>(level) / 255.0F + 0.055F) / 1.055F, 2.4F);
    const float a = 2.51F - 2.43F * y;
    const float b = 0.03F - 0.59F * y;
    return (std::sqrt(b * b + 4.0F * a * 0.14F * y) - b) / (2.0F * a);
}

// The share of pixels whose radiance is further apart than a rounded vertex or a shadow texel's edge moves it.
inline double differing_share(const std::vector<float> &a, const std::vector<float> &b)
{
    if (a.empty() || a.size() != b.size()) { return 1.0; }
    std::size_t differing = 0;
    for (std::size_t i = 0; i + 3U < a.size(); i += 4U) {
        const float x = a[i] + a[i + 1U] + a[i + 2U];
        const float y = b[i] + b[i + 1U] + b[i + 2U];
        if (std::abs(x - y) > 0.05F * std::max({ x, y, 0.1F })) { ++differing; }
    }
    return static_cast<double>(differing) / static_cast<double>(a.size() / 4U);
}

// The direction a cube face's texel looks along, u and v from its top left; the faces lie in SKYBOX_FACES's order.
inline glm::vec3 face_direction(std::size_t face, float u, float v)
{
    const float a = 2.0F * u - 1.0F;
    const float b = 1.0F - 2.0F * v;
    const std::array<glm::vec3, 6> through = { glm::vec3(1.0F, b, -a),
        glm::vec3(-1.0F, b, a),
        glm::vec3(a, 1.0F, -b),
        glm::vec3(a, -1.0F, b),
        glm::vec3(a, b, 1.0F),
        glm::vec3(-a, b, -1.0F) };
    return glm::normalize(through[face]);
}

using SkyColour = std::array<unsigned char, 3>;

// A skybox in a temp folder for KATAGLYPHIS_SKYBOX_DIR, removed with the handle.
class TempSkybox
{
  public:
    // Six faces `size` texels wide, each texel in the colour of the direction it looks along.
    TempSkybox(int size, const std::function<SkyColour(const glm::vec3 &)> &colour)
    {
        constexpr std::array<const char *, 6> kFaces = { "RT.png", "LF.png", "UP.png", "DN.png", "FT.png", "BK.png" };
        for (std::size_t face = 0; face < kFaces.size(); ++face) {
            std::vector<unsigned char> texels;
            for (int row = 0; row < size; ++row) {
                for (int column = 0; column < size; ++column) {
                    const glm::vec2 at((static_cast<float>(column) + 0.5F) / static_cast<float>(size),
                      (static_cast<float>(row) + 0.5F) / static_cast<float>(size));
                    const SkyColour texel = colour(face_direction(face, at.x, at.y));
                    texels.insert(texels.end(), texel.begin(), texel.end());
                }
            }
            const std::string path = (dir_.path() / kFaces[face]).string();
            written_ = written_ && stbi_write_png(path.c_str(), size, size, 3, texels.data(), size * 3) != 0;
        }
    }

    [[nodiscard]] bool written() const { return written_; }
    [[nodiscard]] std::string string() const { return dir_.path().string(); }

  private:
    ScopedTempDir dir_{ "sky" };
    bool written_{ !dir_.path().empty() };
};

struct SkyLitMode
{
    const char *name;
    RasterizationMode raster;
    bool raytracing;
    bool pathTracing;
};

inline std::vector<SkyLitMode> every_mode(EngineHarness &harness)
{
    std::vector<SkyLitMode> modes = { SkyLitMode{ "forward", RasterizationMode::Forward, false, false },
        SkyLitMode{ "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(SkyLitMode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(SkyLitMode{ "path traced", RasterizationMode::Forward, false, true });
    }
    return modes;
}

// How many frames a mode takes until its image stands.
inline int choose_mode(EngineHarness &harness, const SkyLitMode &mode)
{
    harness.settings.renderer.rasterizationMode = mode.raster;
    harness.settings.renderer.raytracing = mode.raytracing;
    harness.settings.renderer.pathTracing = mode.pathTracing;
    return mode.pathTracing ? path_traced_history(8, 8) : SETTLE_FRAMES;
}

inline void set_sun(GUISceneSharedVars &scene_vars, const glm::vec3 &towards_sun)
{
    for (int axis = 0; axis < 3; ++axis) { scene_vars.directional_light_direction[axis] = towards_sun[axis]; }
}

struct HdrPicture
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<float> rgba;

    [[nodiscard]] glm::dvec3 at(uint32_t x, uint32_t y) const
    {
        const float *texel = &rgba[(static_cast<std::size_t>(y) * width + x) * 4U];
        return { texel[0], texel[1], texel[2] };
    }
};

// What `mode` shows once it has settled; the path tracer's mean starts over and takes `frames` frames.
inline HdrPicture settled_picture(EngineHarness &harness, const SkyLitMode &mode, int frames)
{
    std::ignore = choose_mode(harness, mode);
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_TRUE(!(mode.raytracing || mode.pathTracing) || harness.feedback.tracingReady) << "a raster frame was drawn";
    harness.settings.renderer.pathTracingRestartRequested = true;
    if (mode.pathTracing) { harness.render_frames(frames - 1); }
    HdrPicture picture;
    picture.rgba = harness.capture_hdr_frame(picture.width, picture.height);
    return picture;
}

}// namespace Kataglyphis::TestSupport::GoldenRender
