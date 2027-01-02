#include "EngineFrame.hpp"
#include "EngineLoadWait.hpp"
#include "GpuTestGuard.hpp"
#include "ScopedEnvVar.hpp"
#include "ScopedValidationErrorCounter.hpp"
#include "renderer/Particles.hpp"
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.fxaa_stage;
import kataglyphis.vulkan.gui;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.scene_config;
import kataglyphis.vulkan.temporal_stage;
import kataglyphis.vulkan.window;

namespace {

using Kataglyphis::TestSupport::ScopedEnvVar;
using Kataglyphis::TestSupport::ScopedValidationErrorCounter;
using Kataglyphis::VulkanRendererInternals::FxaaStage;
using Kataglyphis::VulkanRendererInternals::FrontendShared::drawnRenderMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::FXAA_MODE_LABELS;
using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::fxaaFilters;
using Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MSAA_MODE_LABELS;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MsaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::msaaSamples;
using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::renderModeLogName;
using Kataglyphis::VulkanRendererInternals::FrontendShared::temporalResolves;

// A missing model never loads, so the scene keeps no TLAS for as long as a test needs one to be missing.
constexpr const char *MISSING_MODEL = "Models/ShadowTest/no_such_model.obj";

// One engine with the editor showing, driven like App::run minus camera input and torn down in the usual order.
struct EditorEngine
{
    Kataglyphis::RenderSettings settings;
    Kataglyphis::RendererFeedback feedback;
    std::unique_ptr<Kataglyphis::Frontend::Window> window;
    std::unique_ptr<Kataglyphis::Scene> scene;
    std::unique_ptr<Kataglyphis::Frontend::GUI> gui;
    std::unique_ptr<Camera> camera;
    std::unique_ptr<Kataglyphis::VulkanRenderer> renderer;

    EditorEngine()
      : window(std::make_unique<Kataglyphis::Frontend::Window>(1200, 768)),
        scene(std::make_unique<Kataglyphis::Scene>()),
        gui(std::make_unique<Kataglyphis::Frontend::GUI>(window.get(), settings, feedback)),
        camera(std::make_unique<Camera>())
    {
        renderer =
          std::make_unique<Kataglyphis::VulkanRenderer>(window.get(), scene.get(), camera.get(), settings, feedback);
        Kataglyphis::TestSupport::attachEditor(*gui, *renderer);
    }
    EditorEngine(const EditorEngine &) = delete;
    EditorEngine &operator=(const EditorEngine &) = delete;

    void frame()
    {
        glfwPollEvents();
        Kataglyphis::TestSupport::renderEditorFrame(*gui, *renderer, scene.get(), camera.get(), settings, feedback);
    }

    void waitForModel()
    {
        Kataglyphis::TestSupport::waitForModelLoad(renderer.get(), [this] { frame(); });
    }

    // Members go in reverse declaration order, the renderer first, as App::run's locals do.
    ~EditorEngine() = default;
};

// One iteration of the App::run frame loop (App.cpp) minus camera input.
void run_frames(EditorEngine &engine, int frame_count, const std::string &mode_label)
{
    // The model parses on a worker thread, so the first frames show an empty scene.
    engine.waitForModel();

    for (int frame = 0; frame < frame_count; ++frame) {
        engine.frame();

        ASSERT_FALSE(engine.renderer->hasDeviceLost())
          << "Device lost in mode '" << mode_label << "' at frame " << frame;
    }
}

}// namespace

TEST(Integration, RenderModesSelectableInGui)
{
    SKIP_WITHOUT_GPU();

    constexpr int frames_per_mode = 3;

    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;

    // Rasterizer, forward shading (the startup default).
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = false;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, frames_per_mode, "forward");

    // The menu and status bars always stay, so the visible editor must hand the renderer an inner rect.
    const auto &scene_viewport = renderer_vars.scene_viewport;
    EXPECT_GT(scene_viewport.y0, 0.0F) << "the menu bar must push the scene's top edge down";
    EXPECT_LT(scene_viewport.y1, 1.0F) << "the status bar must lift the scene's bottom edge";
    EXPECT_GE(scene_viewport.x0, 0.0F);
    EXPECT_LE(scene_viewport.x1, 1.0F);
    EXPECT_LT(scene_viewport.x0, scene_viewport.x1);
    EXPECT_LT(scene_viewport.y0, scene_viewport.y1);

    // Hidden, the editor must give the scene the whole image again, as the goldens rely on.
    engine.gui->setOverlayVisible(false);
    run_frames(engine, 1, "editor-hidden");
    EXPECT_FLOAT_EQ(scene_viewport.x0, 0.0F);
    EXPECT_FLOAT_EQ(scene_viewport.y0, 0.0F);
    EXPECT_FLOAT_EQ(scene_viewport.x1, 1.0F);
    EXPECT_FLOAT_EQ(scene_viewport.y1, 1.0F);
    engine.gui->setOverlayVisible(true);

    // Rasterizer, deferred shading.
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    run_frames(engine, frames_per_mode, "deferred");

    // Back to forward: mode switches must be repeatable in both directions.
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, frames_per_mode, "forward-again");

    if (engine.renderer->tracesRays()) {
        renderer_vars.raytracing = true;
        renderer_vars.pathTracing = false;
        run_frames(engine, frames_per_mode, "raytracing");

        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        run_frames(engine, frames_per_mode, "path-tracing");

        renderer_vars.pathTracing = false;
        run_frames(engine, frames_per_mode, "back-to-raster");
    } else {
        GTEST_LOG_(INFO) << "Hardware raytracing not supported - raytracing/path tracing modes not exercised.";
    }

    // EditorEngine tears down in App::run's order: the renderer first, while the scene and GUI keep its device alive.
}

// The renderer draws by this rule and the editor shows it, so an RT/PT pick reads raster until a TLAS exists.
TEST(RenderModeUnit, DrawnModeIsRasterUntilTracingIsAvailable)
{
    EXPECT_EQ(drawnRenderMode(false, false, true), 0);
    EXPECT_EQ(drawnRenderMode(true, false, true), 1);
    EXPECT_EQ(drawnRenderMode(false, true, true), 2);
    EXPECT_EQ(drawnRenderMode(true, false, false), 0) << "ray tracing picked before the TLAS exists draws raster";
    EXPECT_EQ(drawnRenderMode(false, true, false), 0) << "path tracing picked before the TLAS exists draws raster";
    // The editor never sets both; when it does not hold, path tracing wins, as GUI::renderMode() reads them.
    EXPECT_EQ(drawnRenderMode(true, true, true), 2);
}

// Raster filters what the raster paths drew, Always every frame; post and the fxaa stage both decide by this rule.
TEST(RenderModeUnit, FxaaFiltersRasterFramesOrEveryFrame)
{
    EXPECT_FALSE(fxaaFilters(FxaaMode::Off, false, true));
    EXPECT_FALSE(fxaaFilters(FxaaMode::Off, true, true));
    EXPECT_TRUE(fxaaFilters(FxaaMode::Raster, false, true));
    EXPECT_FALSE(fxaaFilters(FxaaMode::Raster, true, true)) << "Raster filtered a traced frame";
    EXPECT_TRUE(fxaaFilters(FxaaMode::Always, false, true));
    EXPECT_TRUE(fxaaFilters(FxaaMode::Always, true, true));
    // A stage without its set or pipeline would leave the swapchain image unwritten and the GUI undrawn.
    for (const FxaaMode mode : { FxaaMode::Raster, FxaaMode::Always }) {
        EXPECT_FALSE(fxaaFilters(mode, false, false))
          << "post rendered into the intermediate of an FXAA that cannot run";
    }
    EXPECT_FALSE(FxaaStage{}.ready()) << "a stage without its sets and pipeline reported ready";
    // Forward starts without MSAA, so the editor starts with FXAA on every frame.
    EXPECT_EQ(GUIRendererSharedVars{}.fxaaMode, FxaaMode::Always);
    // The labels the editor shows, in the enum's order.
    EXPECT_STREQ(FXAA_MODE_LABELS[static_cast<std::size_t>(FxaaMode::Off)], "Off");
    EXPECT_STREQ(FXAA_MODE_LABELS[static_cast<std::size_t>(FxaaMode::Raster)], "Raster");
    EXPECT_STREQ(FXAA_MODE_LABELS[static_cast<std::size_t>(FxaaMode::Always)], "Always");
}

// The forward pass's samples: one unless asked, so the default frame is the one before MSAA.
TEST(RenderModeUnit, MsaaIsOffByDefaultAndTakesFourSamples)
{
    EXPECT_EQ(GUIRendererSharedVars{}.msaaMode, MsaaMode::Off);
    EXPECT_EQ(msaaSamples(MsaaMode::Off), 1U);
    EXPECT_EQ(msaaSamples(MsaaMode::Four), 4U);
    ASSERT_EQ(MSAA_MODE_LABELS.size(), 2U);
    EXPECT_STREQ(MSAA_MODE_LABELS[static_cast<std::size_t>(MsaaMode::Off)], "Off");
    EXPECT_STREQ(MSAA_MODE_LABELS[static_cast<std::size_t>(MsaaMode::Four)], "4x");
}

// A path-traced frame keeps the path tracer's own mean, so it takes no jitter and no resolve; the switch starts off.
TEST(RenderModeUnit, TemporalAaResolvesRasterAndRayTracedFrames)
{
    GUIRendererSharedVars vars{};
    EXPECT_FALSE(vars.temporal_aa);
    for (int mode = 0; mode <= 2; ++mode) { EXPECT_FALSE(temporalResolves(vars, mode)) << "off, mode " << mode; }
    vars.temporal_aa = true;
    EXPECT_TRUE(temporalResolves(vars, 0)) << "raster";
    EXPECT_TRUE(temporalResolves(vars, 1)) << "ray traced";
    EXPECT_FALSE(temporalResolves(vars, 2)) << "path traced";
    EXPECT_FALSE(Kataglyphis::VulkanRendererInternals::TemporalStage{}.ready())
      << "a stage without its sets, pipelines and pictures reported ready";
}

// The renderer's submit-failure log once named the GUI's pick, ray tracing first, even while raster was drawn.
TEST(RenderModeUnit, SubmitLogNamesTheDrawnMode)
{
    EXPECT_STREQ(renderModeLogName(drawnRenderMode(true, false, false)), "rasterizer")
      << "a ray-tracing pick without a TLAS draws raster, so the log must say so";
    EXPECT_STREQ(renderModeLogName(drawnRenderMode(false, true, false)), "rasterizer");
    EXPECT_STREQ(renderModeLogName(drawnRenderMode(true, false, true)), "raytracing");
    EXPECT_STREQ(renderModeLogName(drawnRenderMode(false, true, true)), "path_tracing");
    EXPECT_STREQ(renderModeLogName(drawnRenderMode(true, true, true)), "path_tracing")
      << "path tracing wins over ray tracing, as drawnRenderMode decides";
}

// Picked while the scene holds nothing to trace, ray tracing must show raster and wait; a model then makes it draw.
TEST(Integration, EditorShowsRasterUntilTheSceneCanBeTraced)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar missing("KATAGLYPHIS_MODEL_OVERRIDE", MISSING_MODEL);
    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;
    renderer_vars.raytracing = true;
    renderer_vars.pathTracing = false;

    engine.waitForModel();
    engine.frame();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    ASSERT_EQ(engine.scene->getModelCount(), 0U) << MISSING_MODEL << " loaded after all";
    EXPECT_FALSE(engine.feedback.tracingReady) << "no model, no TLAS: nothing can be traced yet";
    EXPECT_EQ(engine.gui->displayedRenderMode(), 0) << "the editor claims ray tracing while raster frames are drawn";
    EXPECT_TRUE(renderer_vars.raytracing) << "the pick must wait for the TLAS, not be dropped";

    // The library's load: a model arrives, and with it a TLAS.
    const int rig_row =
      sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), "Models/ShadowTest/shadow_rig.obj");
    ASSERT_GE(rig_row, 0) << "the shadow rig is not in the model library";
    auto &scene_vars = engine.settings.scene;
    scene_vars.selected_model_index = rig_row;
    scene_vars.model_reload_requested = true;
    engine.frame();
    engine.waitForModel();
    engine.frame();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the shadow rig did not load";
    if (engine.renderer->tracesRays()) {
        EXPECT_TRUE(engine.feedback.tracingReady);
        EXPECT_EQ(engine.gui->displayedRenderMode(), 1) << "the model has loaded, so ray tracing now draws";
        EXPECT_EQ(engine.feedback.visibility.meshes_drawn, 0U) << "a traced frame must not run the raster pass";
    } else {
        EXPECT_FALSE(engine.feedback.tracingReady);
        EXPECT_EQ(engine.gui->displayedRenderMode(), 0) << "without hardware ray tracing every frame is raster";
    }
}

// The switch shows Raster while a tracing pick waits for a TLAS; a press on that Raster segment must drop the pick.
TEST(Integration, RasterSegmentCancelsAPendingTracingPick)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar missing("KATAGLYPHIS_MODEL_OVERRIDE", MISSING_MODEL);
    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;
    renderer_vars.raytracing = true;
    renderer_vars.pathTracing = false;
    engine.waitForModel();
    engine.frame();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    ASSERT_EQ(engine.gui->displayedRenderMode(), 0) << "with no TLAS the switch must show Raster";
    ASSERT_TRUE(renderer_vars.raytracing);

    // The menu bar's switch: segment 0 of "##renderer_switch", inside BeginMenuBar's "##MenuBar" ID scope.
    ImGuiWindow *menu_bar = ImGui::FindWindowByName("##MainMenuBar");
    ASSERT_NE(menu_bar, nullptr) << "the editor drew no main menu bar";
    const ImGuiID menu_scope = ImGui::GetIDWithSeed("##MenuBar", nullptr, menu_bar->ID);
    const ImGuiID raster_segment =
      ImGui::GetIDWithSeed(0, ImGui::GetIDWithSeed("##renderer_switch", nullptr, menu_scope));
    ImGui::ActivateItemByID(raster_segment);
    engine.frame();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());

    EXPECT_EQ(ImGui::GetCurrentContext()->LastActiveId, raster_segment)
      << "the press reached no item: the switch's ID scope moved, so this test presses nothing";
    EXPECT_FALSE(renderer_vars.raytracing) << "pressing the shown Raster segment left the pending ray-tracing pick";
    EXPECT_FALSE(renderer_vars.pathTracing);
}

// One set of scene targets serves every frame in flight, and only the drawn raster path's exist, as Rust's pool keeps.
TEST(Integration, SceneTargetsAreOneSetOfTheDrawnRasterPath)
{
    SKIP_WITHOUT_GPU();

    // A small scene: the targets are measured, and its TLAS lets the traced frames run.
    const ScopedEnvVar rig("KATAGLYPHIS_MODEL_OVERRIDE", "Models/ShadowTest/shadow_rig.obj");
    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, 2, "forward");
    ASSERT_GE(engine.renderer->swapChainImageCount(), 2U) << "one swapchain image cannot tell one set from one each";

    // A traced frame runs no SSAO, so it holds no prepass depth.
    const auto expect_targets_of = [&engine](RasterizationMode drawn, const std::string &when, bool traced = false) {
        const Kataglyphis::SceneTargetFootprint footprint = engine.renderer->sceneTargetFootprint();
        const vk::Extent2D extent = engine.renderer->sceneExtent();
        EXPECT_EQ(footprint.extent, extent) << when;
        const vk::DeviceSize pixels = static_cast<vk::DeviceSize>(extent.width) * extent.height;
        // RGBA16F, so one image holds at least 8 bytes a pixel and a second one would double it.
        EXPECT_EQ(footprint.color.images, 1U) << when << ": the HDR target is not one for every frame in flight";
        EXPECT_GE(footprint.color.bytes, pixels * 8U) << when;
        EXPECT_LT(footprint.color.bytes, pixels * 16U) << when;
        EXPECT_EQ(footprint.fxaa.images, 1U) << when << ": FXAA's intermediate is not one for every frame in flight";
        const bool forward = drawn == RasterizationMode::Forward;
        // The depth and the SSAO prepass; the four G-buffer targets and their depth.
        const std::uint32_t forward_images = traced ? 1U : 2U;
        EXPECT_EQ(footprint.forward.images, forward ? forward_images : 0U) << when << ": the forward targets";
        EXPECT_EQ(footprint.deferred.images, forward ? 0U : 5U) << when << ": the deferred targets";
        EXPECT_EQ(footprint.post.images, traced ? 2U : 4U) << when << ": bloom's two, and SSAO's two in a raster frame";
        if (forward) {
            EXPECT_GE(footprint.forward.bytes, pixels * 4U * vk::DeviceSize{ forward_images }) << when;
        } else {
            EXPECT_GE(footprint.deferred.bytes, pixels * 28U) << when;
        }
    };
    expect_targets_of(RasterizationMode::Forward, "forward start");

    // The first deferred frame allocates the G-buffer, and the forward depth goes.
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    run_frames(engine, 2, "deferred");
    expect_targets_of(RasterizationMode::Deferred, "deferred");

    // A resize recreates only the drawn path's.
    engine.renderer->recreateSwapChain();
    run_frames(engine, 1, "deferred-resized");
    expect_targets_of(RasterizationMode::Deferred, "deferred after a swapchain recreation");

    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, 2, "forward-again");
    expect_targets_of(RasterizationMode::Forward, "forward again");

    // The footprint holds every extent-sized image, so a target made per swapchain image grows the allocator past it.
    const auto allocated = [&engine] {
        VmaTotalStatistics stats{};
        vmaCalculateStatistics(engine.renderer->sharedDevice()->getVmaAllocator(), &stats);
        return static_cast<double>(stats.total.statistics.allocationBytes);
    };
    const double allocated_before = allocated();
    const double footprint_before = static_cast<double>(engine.renderer->sceneTargetFootprint().totalBytes());
    glfwSetWindowSize(engine.window->get_window(), 1000, 640);
    run_frames(engine, 2, "forward-smaller");
    int framebuffer_width = 0;
    int framebuffer_height = 0;
    glfwGetFramebufferSize(engine.window->get_window(), &framebuffer_width, &framebuffer_height);
    ASSERT_EQ(engine.renderer->sceneExtent(),
      (vk::Extent2D{ static_cast<uint32_t>(framebuffer_width), static_cast<uint32_t>(framebuffer_height) }))
      << "the scene extent did not follow the window";
    const double footprint_shrink =
      footprint_before - static_cast<double>(engine.renderer->sceneTargetFootprint().totalBytes());
    ASSERT_GT(footprint_shrink, 0.0) << "a smaller window freed no target memory";
    EXPECT_NEAR(allocated_before - allocated(), footprint_shrink, 0.01 * footprint_shrink + 65536.0)
      << "the allocator shrank by more or less than the scene targets did: an extent-sized image is missing from "
         "sceneTargetFootprint(), or is made once per swapchain image";
    expect_targets_of(RasterizationMode::Forward, "forward at a smaller extent");

    // A traced frame keeps the picked raster path's but SSAO's prepass: without a TLAS the same pick draws raster.
    if (engine.renderer->tracesRays()) {
        // One path per pixel and frame: the targets are measured, not the image.
        renderer_vars.pathTracingSamplesPerPixel = 1;
        renderer_vars.pathTracingMaxBounces = 1;
        renderer_vars.raytracing = true;
        run_frames(engine, 2, "ray traced");
        ASSERT_TRUE(engine.feedback.tracingReady) << "the shadow rig has no TLAS";
        expect_targets_of(RasterizationMode::Forward, "ray traced", true);
        EXPECT_EQ(engine.renderer->sceneTargetFootprint().traced.images, 1U) << "the traced depth, and no history";
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        renderer_vars.rasterizationMode = RasterizationMode::Deferred;
        run_frames(engine, 2, "path traced");
        expect_targets_of(RasterizationMode::Deferred, "path traced with deferred picked", true);
        EXPECT_EQ(engine.renderer->sceneTargetFootprint().traced.images, 2U) << "the path tracer's history and depth";
        renderer_vars.pathTracing = false;
    }
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// VMA keeps a free range as long as Debug's gap apart for good, and then aborts at the device's end as if one leaked.
TEST(Integration, FreedBuffersLeaveOneWholeFreeRange)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar no_model("KATAGLYPHIS_MODEL_OVERRIDE", MISSING_MODEL);
    const EditorEngine engine;
    VmaAllocator const allocator = engine.renderer->sharedDevice()->getVmaAllocator();
    constexpr VkDeviceSize kAlignment = 1024;
    constexpr VkDeviceSize kStep = 16;
    VkBufferCreateInfo buffer_info{};
    buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_info.size = kStep;
    buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo allocation_info{};
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO;
    VmaPoolCreateInfo pool_info{};
    ASSERT_EQ(
      vmaFindMemoryTypeIndexForBufferInfo(allocator, &buffer_info, &allocation_info, &pool_info.memoryTypeIndex),
      VK_SUCCESS);
    pool_info.blockSize = 64U * kAlignment;
    pool_info.maxBlockCount = 1;
    ASSERT_EQ(vmaCreatePool(allocator, &pool_info, &allocation_info.pool), VK_SUCCESS);
    // The second buffer's alignment leaves a hole behind the first one's gap, a different one for every size.
    for (buffer_info.size = kStep; buffer_info.size <= kAlignment; buffer_info.size += kStep) {
        std::array<VkBuffer, 2> buffers{};
        std::array<VmaAllocation, 2> allocations{};
        for (std::size_t i = 0; i < buffers.size(); ++i) {
            ASSERT_EQ(vmaCreateBufferWithAlignment(
                        allocator, &buffer_info, &allocation_info, kAlignment, &buffers[i], &allocations[i], nullptr),
              VK_SUCCESS);
        }
        for (std::size_t i = 0; i < buffers.size(); ++i) { vmaDestroyBuffer(allocator, buffers[i], allocations[i]); }
        VmaDetailedStatistics stats{};
        vmaCalculatePoolStatistics(allocator, allocation_info.pool, &stats);
        EXPECT_EQ(stats.statistics.allocationCount, 0U);
        EXPECT_EQ(stats.unusedRangeCount, 1U) << "two buffers of " << buffer_info.size << " bytes left a split block";
    }
    vmaDestroyPool(allocator, allocation_info.pool);
}

// What the profiler's Memory tab shows: the allocator's own totals, and a budget only from a driver that tells one.
TEST(Integration, TheMemoryReadingIsTheAllocatorsOwn)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar rig("KATAGLYPHIS_MODEL_OVERRIDE", "Models/ShadowTest/shadow_rig.obj");
    EditorEngine engine;
    run_frames(engine, 3, "forward");
    EXPECT_GT(engine.feedback.memory.inUse, 0U) << "the editor was told nothing";

    const auto memory = engine.renderer->readMemoryUse();
    VmaTotalStatistics stats{};
    vmaCalculateStatistics(engine.renderer->sharedDevice()->getVmaAllocator(), &stats);
    EXPECT_EQ(memory.inUse, stats.total.statistics.allocationBytes);
    EXPECT_EQ(memory.reserved, stats.total.statistics.blockBytes);
    EXPECT_EQ(memory.allocations, stats.total.statistics.allocationCount);
    EXPECT_EQ(memory.blocks, stats.total.statistics.blockCount);
    EXPECT_GE(memory.reserved, memory.inUse);
    EXPECT_EQ(memory.passTargets, engine.renderer->sceneTargetFootprint().totalBytes());
    EXPECT_GT(memory.inUse, memory.passTargets);

    const bool budget = engine.renderer->sharedDevice()->supportsMemoryBudget();
    GTEST_LOG_(INFO) << (budget ? "the driver" : "no driver") << " tells a budget: " << memory.cardUse << " of "
                     << memory.cardBudget << " bytes";
    EXPECT_EQ(memory.cardBudget > 0U, budget);
    if (!budget) { EXPECT_EQ(memory.cardUse, 0U); }

    // A smaller window's targets show in the next reading.
    glfwSetWindowSize(engine.window->get_window(), 640, 480);
    run_frames(engine, 2, "smaller");
    EXPECT_LT(engine.renderer->readMemoryUse().passTargets, memory.passTargets);
}

// A feature's targets exist only while it draws, as Rust's pool backs what a frame declares.
TEST(Integration, FeatureTargetsExistOnlyWhileTheirFeatureDraws)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar rig("KATAGLYPHIS_MODEL_OVERRIDE", "Models/ShadowTest/shadow_rig.obj");
    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;
    auto &scene_vars = engine.settings.scene;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    renderer_vars.ssao_strength = 0.7F;
    scene_vars.clouds_enabled = false;
    // Its bake lands on any later frame, and its texture would count against what a feature frees.
    scene_vars.sky_visibility_enabled = false;
    // Enough frames for every frame in flight to complete, so what a switch retired is released.
    constexpr int kSettle = 6;
    run_frames(engine, kSettle, "forward with SSAO");

    const auto allocated = [&engine] {
        VmaTotalStatistics stats{};
        vmaCalculateStatistics(engine.renderer->sharedDevice()->getVmaAllocator(), &stats);
        return static_cast<double>(stats.total.statistics.allocationBytes);
    };
    const vk::Extent2D extent = engine.renderer->sceneExtent();
    const vk::DeviceSize pixels = static_cast<vk::DeviceSize>(extent.width) * extent.height;
    // A released group's bytes leave the allocator too, so none is merely dropped from the count.
    const auto expect_released = [&](const char *name,
                                   vk::DeviceSize before_bytes,
                                   vk::DeviceSize after_bytes,
                                   double allocated_before,
                                   vk::DeviceSize min_bytes_per_pixel) {
        ASSERT_GT(before_bytes, after_bytes) << name << " freed nothing";
        const double freed = static_cast<double>(before_bytes - after_bytes);
        EXPECT_GE(before_bytes - after_bytes, pixels * min_bytes_per_pixel) << name;
        EXPECT_NEAR(allocated_before - allocated(), freed, 0.01 * freed + 65536.0)
          << name << ": the allocator did not shrink by the targets' bytes";
        EXPECT_EQ(engine.renderer->retiredSceneResourceCount(), 0U) << name << ": the retired targets were never freed";
    };

    Kataglyphis::SceneTargetFootprint footprint = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(footprint.forward.images, 2U) << "the forward depth and SSAO's prepass depth";
    EXPECT_EQ(footprint.post.images, 4U) << "bloom's two pictures and SSAO's";
    EXPECT_EQ(footprint.clouds.images, 0U) << "the clouds' targets exist with the clouds off";
    EXPECT_EQ(footprint.traced.images, 0U) << "the traced targets exist in a raster mode";
    EXPECT_EQ(footprint.temporal.images, 0U) << "the temporal mean exists with temporal AA off";
    const std::uint64_t drains = engine.renderer->deviceIdleWaitCount();

    // SSAO off: its prepass depth goes, 4 B/px of D32, and its two pictures, as much, behind the frames in flight.
    const ScopedValidationErrorCounter ssao_validation_errors;
    double allocated_before = allocated();
    renderer_vars.ssao_strength = 0.0F;
    run_frames(engine, kSettle, "forward without SSAO");
    const Kataglyphis::SceneTargetFootprint without_ssao = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(without_ssao.forward.images, 1U) << "SSAO's prepass depth outlived SSAO";
    EXPECT_EQ(without_ssao.post.images, 2U) << "SSAO's pictures outlived SSAO";
    expect_released("SSAO's prepass depth and pictures",
      footprint.forward.bytes + footprint.post.bytes,
      without_ssao.forward.bytes + without_ssao.post.bytes,
      allocated_before,
      8U);
    renderer_vars.ssao_strength = 0.7F;
    run_frames(engine, kSettle, "forward with SSAO again");
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().forward.images, 2U) << "SSAO came back without its depth";
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().post.images, 4U) << "SSAO came back without its pictures";
    EXPECT_EQ(ssao_validation_errors.errorCount(), 0) << "a lit pass bound an occlusion that does not exist";

    // The clouds' full and half-resolution targets, 10 B/px of RGBA16F, exist from their first frame to the last.
    scene_vars.cloud_half_resolution = true;
    scene_vars.clouds_enabled = true;
    run_frames(engine, kSettle, "forward with clouds");
    footprint = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(footprint.clouds.images, 2U) << "the clouds drew without their targets";
    EXPECT_GE(footprint.clouds.bytes, pixels * 8U);
    const std::vector<std::string> recorded = engine.renderer->renderStageRegistry().lastRecorded();
    EXPECT_NE(std::find(recorded.begin(), recorded.end(), "clouds"), recorded.end()) << "the clouds did not draw";

    // A march at full resolution keeps no half-resolution target, 2 B/px, though its set has a binding for one.
    {
        const ScopedValidationErrorCounter validation_errors;
        allocated_before = allocated();
        scene_vars.cloud_half_resolution = false;
        run_frames(engine, kSettle, "forward with clouds at full resolution");
        const Kataglyphis::SceneTargetFootprint full_march = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(full_march.clouds.images, 1U) << "the half-resolution target outlived the half-resolution march";
        expect_released(
          "the clouds' half target", footprint.clouds.bytes, full_march.clouds.bytes, allocated_before, 2U);
        scene_vars.cloud_half_resolution = true;
        run_frames(engine, kSettle, "forward with clouds at half resolution again");
        EXPECT_EQ(engine.renderer->sceneTargetFootprint().clouds.images, 2U);
        EXPECT_EQ(validation_errors.errorCount(), 0) << "a march bound a target that does not exist";
    }
    allocated_before = allocated();
    scene_vars.clouds_enabled = false;
    run_frames(engine, kSettle, "forward without clouds");
    const Kataglyphis::SceneTargetFootprint without_clouds = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(without_clouds.clouds.images, 0U) << "the clouds' targets outlived the clouds";
    expect_released("the clouds' targets", footprint.clouds.bytes, without_clouds.clouds.bytes, allocated_before, 8U);
    scene_vars.clouds_enabled = true;
    run_frames(engine, kSettle, "forward with clouds again");
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().clouds.images, 2U);
    scene_vars.clouds_enabled = false;
    run_frames(engine, kSettle, "forward without clouds again");

    // The last mean and the next one, 16 B/px of RGBA16F, exist while temporal AA runs.
    renderer_vars.temporal_aa = true;
    run_frames(engine, kSettle, "forward with temporal AA");
    footprint = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(footprint.temporal.images, 2U) << "temporal AA drew without its pictures";
    EXPECT_GE(footprint.temporal.bytes, pixels * 16U);
    allocated_before = allocated();
    renderer_vars.temporal_aa = false;
    run_frames(engine, kSettle, "forward without temporal AA");
    const Kataglyphis::SceneTargetFootprint without_temporal = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(without_temporal.temporal.images, 0U) << "the temporal mean outlived temporal AA";
    expect_released(
      "the temporal mean", footprint.temporal.bytes, without_temporal.temporal.bytes, allocated_before, 16U);
    EXPECT_EQ(engine.renderer->deviceIdleWaitCount(), drains) << "an SSAO, clouds or temporal AA switch drained the "
                                                                 "device";

    // The particles' buffers exist while the scene has an emitter.
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().particleBytes, 0U) << "particle buffers without an emitter";
    ASSERT_TRUE(addEmitter(engine.settings.particles, Kataglyphis::VulkanRendererInternals::ParticleEmitter{}));
    run_frames(engine, kSettle, "forward with particles");
    EXPECT_GT(engine.renderer->sceneTargetFootprint().particleBytes, 0U);
    engine.settings.particles.count = 0;
    run_frames(engine, kSettle, "forward without particles");
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().particleBytes, 0U) << "their buffers outlived the last emitter";
    EXPECT_EQ(engine.renderer->deviceIdleWaitCount(), drains) << "an emitter that came or went drained the device";

    // The lit levels, 8 B/px and a third more, and the nearest depths, 1 B/px, exist while a deferred frame mirrors.
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    run_frames(engine, kSettle, "deferred without extras");
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().post.images, 4U) << "SSAO's way exists without bent normals";
    if (engine.feedback.offersReflections) {
        renderer_vars.reflections = true;
        run_frames(engine, kSettle, "deferred with reflections");
        footprint = engine.renderer->sceneTargetFootprint();
        EXPECT_GE(footprint.reflectionBytes, pixels * 9U) << "the reflections drew without their pictures";
        allocated_before = allocated();
        renderer_vars.reflections = false;
        run_frames(engine, kSettle, "deferred without reflections");
        const Kataglyphis::SceneTargetFootprint plain = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(plain.reflectionBytes, 0U) << "the reflections' pictures outlived them";
        expect_released(
          "the reflections' pictures", footprint.reflectionBytes, plain.reflectionBytes, allocated_before, 9U);
    }
    // Bent normals keep the hidden light's way beside each of SSAO's pictures.
    renderer_vars.bent_normals = true;
    run_frames(engine, kSettle, "deferred with bent normals");
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().post.images, 6U) << "bent normals drew without a way";
    renderer_vars.bent_normals = false;
    run_frames(engine, kSettle, "deferred without bent normals");
    EXPECT_EQ(engine.renderer->sceneTargetFootprint().post.images, 4U) << "the way outlived bent normals";
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, kSettle, "forward after the extras");

    // Traced shadows and AO keep 56 B/px of buffers while a deferred frame traces either.
    if (engine.renderer->supportsHardwareRaytracing()) {
        renderer_vars.rasterizationMode = RasterizationMode::Deferred;
        run_frames(engine, kSettle, "deferred");
        EXPECT_EQ(engine.renderer->sceneTargetFootprint().tracedOcclusionBytes, 0U);
        renderer_vars.traced_ao = true;
        run_frames(engine, kSettle, "deferred with traced AO");
        footprint = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(footprint.tracedOcclusionBytes, pixels * 56U) << "traced AO drew without its pictures";
        EXPECT_EQ(footprint.post.images, 2U) << "SSAO's pictures outlived SSAO";
        allocated_before = allocated();
        renderer_vars.traced_ao = false;
        run_frames(engine, kSettle, "deferred without traced AO");
        const Kataglyphis::SceneTargetFootprint untraced = engine.renderer->sceneTargetFootprint();
        // SSAO's pictures came back with the maps' occlusion, so their bytes are discounted.
        const double ssao_bytes = static_cast<double>(untraced.post.bytes - footprint.post.bytes);
        expect_released("the traced occlusion's pictures",
          footprint.tracedOcclusionBytes,
          untraced.tracedOcclusionBytes,
          allocated_before + ssao_bytes,
          56U);
        renderer_vars.rasterizationMode = RasterizationMode::Forward;
        run_frames(engine, kSettle, "forward after deferred");
    }

    // The traced depth, 4 B/px, exists while a traced mode draws, the history, 16 B/px, while the path tracer does.
    if (engine.renderer->tracesRays()) {
        renderer_vars.pathTracingSamplesPerPixel = 1;
        renderer_vars.pathTracingMaxBounces = 1;
        renderer_vars.pathTracing = true;
        run_frames(engine, kSettle, "path traced");
        ASSERT_TRUE(engine.feedback.tracingReady) << "the shadow rig has no TLAS";
        footprint = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(footprint.traced.images, 2U) << "the path tracer drew without its targets";
        EXPECT_GE(footprint.traced.bytes, pixels * 20U);
        EXPECT_EQ(footprint.forward.images, 1U) << "SSAO's prepass depth outlived the raster pass";
        EXPECT_EQ(footprint.post.images, 2U) << "SSAO's pictures outlived the raster pass";
        allocated_before = allocated();
        renderer_vars.pathTracing = false;
        run_frames(engine, kSettle, "raster after path tracing");
        const Kataglyphis::SceneTargetFootprint raster = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(raster.traced.images, 0U) << "the traced targets outlived the traced mode";
        EXPECT_EQ(raster.forward.images, 2U) << "SSAO came back without its prepass depth";
        // The raster frame made SSAO's prepass depth and pictures again, so their bytes are discounted.
        const double ssao_bytes = static_cast<double>(raster.forward.bytes + raster.post.bytes)
                                  - static_cast<double>(footprint.forward.bytes + footprint.post.bytes);
        expect_released(
          "the traced targets", footprint.traced.bytes, raster.traced.bytes, allocated_before + ssao_bytes, 20U);
        // A new history starts the mean over.
        renderer_vars.pathTracing = true;
        run_frames(engine, 2, "path traced again");
        EXPECT_EQ(engine.feedback.pathTracingAccumulatedSamples, 2U) << "the mean kept samples of a released history";

        run_frames(engine, kSettle, "path traced, settled");
        footprint = engine.renderer->sceneTargetFootprint();
        allocated_before = allocated();
        renderer_vars.pathTracing = false;
        renderer_vars.raytracing = true;
        // Its trace binds the set whose history has gone.
        const ScopedValidationErrorCounter validation_errors;
        run_frames(engine, kSettle, "ray traced after path tracing");
        const Kataglyphis::SceneTargetFootprint ray_traced = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(ray_traced.traced.images, 1U) << "the ray tracer pays for a history it never reads";
        EXPECT_GE(ray_traced.traced.bytes, pixels * 4U);
        EXPECT_LT(ray_traced.traced.bytes, pixels * 8U);
        expect_released(
          "the path tracer's history", footprint.traced.bytes, ray_traced.traced.bytes, allocated_before, 16U);
        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        run_frames(engine, 2, "path traced after ray tracing");
        EXPECT_EQ(engine.renderer->sceneTargetFootprint().traced.images, 2U);
        EXPECT_EQ(engine.feedback.pathTracingAccumulatedSamples, 2U) << "the mean kept samples of a released history";
        EXPECT_EQ(validation_errors.errorCount(), 0) << "a traced frame bound a history that does not exist";
        renderer_vars.pathTracing = false;
    }
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Either once drained the GPU: the switch over the clouds' depth, the step over every target the frames in flight read.
TEST(Integration, TracedSwitchesAndRenderScaleStepsNeverWaitForTheGpu)
{
    SKIP_WITHOUT_GPU();
    using Kataglyphis::VulkanRendererInternals::CommandBufferManager::singleUseSubmitCount;

    const ScopedEnvVar rig("KATAGLYPHIS_MODEL_OVERRIDE", "Models/ShadowTest/shadow_rig.obj");
    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;
    renderer_vars.ssao_strength = 0.7F;
    renderer_vars.auto_exposure = true;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    renderer_vars.pathTracingDenoise = true;
    // Its bake lands whenever the worker is done, with an upload of its own.
    engine.settings.scene.sky_visibility_enabled = false;
    engine.settings.scene.clouds_enabled = true;
    engine.settings.scene.cloud_half_resolution = true;
    // Enough frames for every frame in flight to complete, so what a change retired is released.
    constexpr int kSettle = 6;
    const bool traces = engine.renderer->tracesRays();
    const ScopedValidationErrorCounter validation_errors;

    const auto expect_no_wait = [&engine](const std::string &name, const auto &change) {
        const std::uint64_t drains = engine.renderer->deviceIdleWaitCount();
        const std::uint64_t waited_submits = singleUseSubmitCount();
        change();
        run_frames(engine, kSettle, name);
        EXPECT_EQ(engine.renderer->deviceIdleWaitCount(), drains) << name << " drained the device";
        EXPECT_EQ(singleUseSubmitCount(), waited_submits) << name << " waited for a submit of its own";
        EXPECT_EQ(engine.renderer->retiredSceneResourceCount(), 0U) << name << ": what it retired was never freed";
    };
    const auto expect_scale_steps = [&](const std::string &mode) {
        for (const float scale : { 0.5F, 0.75F, 1.0F }) {
            const std::string name = mode + " to scale " + std::to_string(scale);
            const vk::Extent2D before = engine.renderer->sceneExtent();
            expect_no_wait(name, [&] { renderer_vars.render_scale = scale; });
            EXPECT_NE(engine.renderer->sceneExtent(), before) << name << " changed nothing";
        }
    };

    // The raster paths' own switch still drains, so each starts settled.
    for (const RasterizationMode raster : { RasterizationMode::Forward, RasterizationMode::Deferred }) {
        const std::string path = raster == RasterizationMode::Forward ? "forward" : "deferred";
        renderer_vars.rasterizationMode = raster;
        run_frames(engine, kSettle, path);
        expect_scale_steps(path);
        // The depth pyramid follows the scene's extent, and so do the forward pass's samples.
        renderer_vars.occlusion_culling_enabled = true;
        run_frames(engine, kSettle, path + " with occlusion culling");
        expect_scale_steps(path + " with occlusion culling");
        renderer_vars.occlusion_culling_enabled = false;
        if (raster == RasterizationMode::Forward) {
            renderer_vars.msaaMode = MsaaMode::Four;
            run_frames(engine, kSettle, path + " with MSAA");
            expect_scale_steps(path + " with MSAA");
            renderer_vars.occlusion_culling_enabled = true;
            run_frames(engine, kSettle, path + " with MSAA and occlusion culling");
            expect_scale_steps(path + " with MSAA and occlusion culling");
            renderer_vars.occlusion_culling_enabled = false;
            renderer_vars.msaaMode = MsaaMode::Off;
        } else {
            expect_no_wait(path + " to reflections", [&] { renderer_vars.reflections = true; });
            expect_no_wait(path + " to bent normals", [&] { renderer_vars.bent_normals = true; });
            expect_scale_steps(path + " with both");
            expect_no_wait(path + " without both", [&] {
                renderer_vars.reflections = false;
                renderer_vars.bent_normals = false;
            });
        }
        // Under temporal AA the picture leaves the scene's extent below scale 1, and a path-traced frame takes it back.
        renderer_vars.temporal_aa = true;
        run_frames(engine, kSettle, path + " with temporal AA");
        expect_scale_steps(path + " with temporal AA");
        if (traces) {
            expect_no_wait(path + " to a smaller scale", [&] { renderer_vars.render_scale = 0.5F; });
            expect_no_wait(path + " to ray tracing", [&] { renderer_vars.raytracing = true; });
            ASSERT_TRUE(engine.feedback.tracingReady) << "the shadow rig has no TLAS";
            expect_no_wait("ray to path tracing", [&] {
                renderer_vars.raytracing = false;
                renderer_vars.pathTracing = true;
            });
            EXPECT_EQ(engine.feedback.pathTracingAccumulatedSamples, static_cast<std::uint64_t>(kSettle));
            expect_no_wait("path tracing to the full scale", [&] { renderer_vars.render_scale = 1.0F; });
            EXPECT_EQ(engine.feedback.pathTracingAccumulatedSamples, static_cast<std::uint64_t>(kSettle))
              << "the mean kept samples of another extent";
            expect_no_wait("path tracing to " + path, [&] { renderer_vars.pathTracing = false; });
        }
        renderer_vars.temporal_aa = false;
    }
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "a frame bound or lost a target it should not have";
}

// Every scene target follows the render scale in every mode, the output's stay, and the path tracer starts over.
TEST(Integration, SceneTargetsFollowTheRenderScale)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar rig("KATAGLYPHIS_MODEL_OVERRIDE", "Models/ShadowTest/shadow_rig.obj");
    EditorEngine engine;
    auto &renderer_vars = engine.settings.renderer;
    auto &scene_vars = engine.settings.scene;
    // Bloom and SSAO draw at half the scene extent, so both run; the clouds' targets exist only while they draw.
    renderer_vars.bloom_strength = 0.6F;
    renderer_vars.ssao_strength = 0.7F;
    scene_vars.clouds_enabled = true;

    // Each path's targets at full scale, which a scaled group is measured against: the same pixel bytes, unrounded.
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, 2, "forward at full scale");
    const Kataglyphis::SceneTargetFootprint full_forward = engine.renderer->sceneTargetFootprint();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    run_frames(engine, 2, "deferred at full scale");
    const Kataglyphis::SceneTargetFootprint full_deferred = engine.renderer->sceneTargetFootprint();
    ASSERT_EQ(full_forward.extent, full_forward.outputExtent);
    ASSERT_GT(full_forward.forward.images, 0U);
    ASSERT_GT(full_deferred.deferred.images, 0U);
    ASSERT_GT(full_forward.clouds.images, 0U);

    const auto expect_scaled = [&engine](
                                 float scale, const Kataglyphis::SceneTargetFootprint &full, const std::string &when) {
        const vk::Extent2D output = engine.renderer->outputExtent();
        ASSERT_EQ(output, full.outputExtent) << when;
        const auto side = [scale](uint32_t length) {
            return std::max<uint32_t>(1U, static_cast<uint32_t>(std::lround(static_cast<float>(length) * scale)));
        };
        const vk::Extent2D scene{ side(output.width), side(output.height) };
        ASSERT_EQ(engine.renderer->sceneExtent(), scene) << when;
        const Kataglyphis::SceneTargetFootprint footprint = engine.renderer->sceneTargetFootprint();
        EXPECT_EQ(footprint.extent, scene) << when;
        EXPECT_EQ(footprint.outputExtent, output) << when;
        const double share = (static_cast<double>(scene.width) * static_cast<double>(scene.height))
                             / (static_cast<double>(output.width) * static_cast<double>(output.height));
        // A group left at the output's extent keeps its full-scale pixel bytes: 4x the scaled at 0.5, 1.8x at 0.75.
        const auto expect_group = [&when](const char *name,
                                    const Kataglyphis::SceneTargetGroup &scaled,
                                    const Kataglyphis::SceneTargetGroup &unscaled,
                                    double expected_share) {
            EXPECT_EQ(scaled.images, unscaled.images) << when << ": " << name;
            // A format without a texel size measures 0, which the comparison below would pass.
            if (unscaled.images > 0) {
                EXPECT_GT(unscaled.pixelBytes, 0U) << when << ": " << name << " has no texel size";
            }
            const double expected = expected_share * static_cast<double>(unscaled.pixelBytes);
            EXPECT_NEAR(static_cast<double>(scaled.pixelBytes),
              expected,
              0.05 * expected + 65536.0 * static_cast<double>(scaled.images))
              << when << ": " << name << " hold " << scaled.pixelBytes << " pixel bytes of " << unscaled.pixelBytes
              << " at full scale";
        };
        expect_group("the HDR target", footprint.color, full.color, share);
        expect_group("the forward depths", footprint.forward, full.forward, share);
        expect_group("the G-buffer and its depth", footprint.deferred, full.deferred, share);
        expect_group("the traced history and depth", footprint.traced, full.traced, share);
        expect_group("bloom's and SSAO's half targets", footprint.post, full.post, share);
        expect_group("the clouds' full and half targets", footprint.clouds, full.clouds, share);
        expect_group("FXAA's intermediate, the output's", footprint.fxaa, full.fxaa, 1.0);
    };

    renderer_vars.render_scale = 0.5F;
    run_frames(engine, 2, "deferred at half scale");
    expect_scaled(0.5F, full_deferred, "deferred at half scale");
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    run_frames(engine, 2, "forward at half scale");
    expect_scaled(0.5F, full_forward, "forward at half scale");

    // The clouds march the scaled depth and post filters them up through its sampler; their resize runs drawn.
    run_frames(engine, 2, "forward with clouds at half scale");
    const std::vector<std::string> recorded = engine.renderer->renderStageRegistry().lastRecorded();
    EXPECT_NE(std::find(recorded.begin(), recorded.end(), "clouds"), recorded.end()) << "the clouds did not draw";
    expect_scaled(0.5F, full_forward, "forward with clouds at half scale");

    // A new scale resizes every scene target without a swapchain recreation.
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.render_scale = 0.75F;
    run_frames(engine, 2, "deferred with clouds at three quarters");
    expect_scaled(0.75F, full_deferred, "deferred with clouds at three quarters");

    // A swapchain recreation keeps the scale.
    engine.renderer->recreateSwapChain();
    run_frames(engine, 1, "deferred with clouds at three quarters, recreated");
    expect_scaled(0.75F, full_deferred, "deferred with clouds at three quarters after a swapchain recreation");

    if (engine.renderer->tracesRays()) {
        // The traced targets exist only while their mode draws, so their full-scale bytes come from a frame of each.
        renderer_vars.rasterizationMode = RasterizationMode::Forward;
        renderer_vars.render_scale = 1.0F;
        // One path per pixel and frame: the history's length is measured, not the image.
        renderer_vars.pathTracingSamplesPerPixel = 1;
        renderer_vars.pathTracingMaxBounces = 1;
        renderer_vars.pathTracing = true;
        run_frames(engine, 2, "path traced at full scale");
        ASSERT_TRUE(engine.feedback.tracingReady) << "the shadow rig has no TLAS";
        const Kataglyphis::SceneTargetFootprint full_path_traced = engine.renderer->sceneTargetFootprint();
        ASSERT_EQ(full_path_traced.traced.images, 2U) << "the path tracer's history and the traced depth";
        renderer_vars.pathTracing = false;
        renderer_vars.raytracing = true;
        run_frames(engine, 2, "ray traced at full scale");
        const Kataglyphis::SceneTargetFootprint full_ray_traced = engine.renderer->sceneTargetFootprint();
        ASSERT_EQ(full_ray_traced.traced.images, 1U) << "the traced depth";
        renderer_vars.render_scale = 0.5F;
        run_frames(engine, 2, "ray traced at half scale");
        expect_scaled(0.5F, full_ray_traced, "ray traced at half scale");

        renderer_vars.raytracing = false;
        renderer_vars.pathTracing = true;
        run_frames(engine, 3, "path traced at half scale");
        expect_scaled(0.5F, full_path_traced, "path traced at half scale");
        EXPECT_EQ(engine.feedback.pathTracingAccumulatedSamples, 3U);
        // Another extent is another image: the running mean starts over, though camera and settings stayed.
        renderer_vars.render_scale = 0.75F;
        run_frames(engine, 1, "path traced at three quarters");
        expect_scaled(0.75F, full_path_traced, "path traced at three quarters");
        EXPECT_EQ(engine.feedback.pathTracingAccumulatedSamples, 1U)
          << "the path tracer kept averaging a history of another extent";
        renderer_vars.pathTracing = false;
    }

    // Under temporal AA the mean, and what is made of it, has the output's size; the scene stays small.
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    renderer_vars.render_scale = 0.5F;
    renderer_vars.temporal_aa = true;
    run_frames(engine, 2, "forward at half scale with temporal AA");
    const vk::Extent2D output = engine.renderer->outputExtent();
    EXPECT_EQ(engine.renderer->sceneExtent(), (vk::Extent2D{ output.width / 2U, output.height / 2U }));
    EXPECT_EQ(engine.renderer->pictureExtent(), output);
    const Kataglyphis::SceneTargetFootprint upscaled = engine.renderer->sceneTargetFootprint();
    EXPECT_EQ(upscaled.color.images, 2U) << "post has no picture of the output's size";
    EXPECT_EQ(upscaled.temporal.pixelBytes, vk::DeviceSize{ 16 } * output.width * output.height);
    renderer_vars.temporal_aa = false;
    run_frames(engine, 2, "forward at half scale without temporal AA");
    expect_scaled(0.5F, full_forward, "forward at half scale, after temporal AA");

    renderer_vars.render_scale = 1.0F;
    run_frames(engine, 1, "back at full scale");
    EXPECT_EQ(engine.renderer->sceneExtent(), engine.renderer->outputExtent());
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}
