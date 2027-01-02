// RendererHost moves the program between adapters in-process. A host that lists one adapter moves to that same one.

#include "ScopedDispatchFault.hpp"
#include "ScopedTempDir.hpp"

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.animation_clock;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui_scene_shared_vars;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.renderer_host;

namespace {

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::RendererHost;
using Kataglyphis::TestSupport::DispatchFault;
using Kataglyphis::TestSupport::ScopedDispatchFault;
using Kataglyphis::TestSupport::ScopedTempDir;
using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeKind;

// Enough for a big scene's parse on a slow host; a move that hangs fails instead of running into the suite's limit.
constexpr int MAX_MOVE_FRAMES = 20000;

struct Picture
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
    bool operator==(const Picture &) const = default;
};

// App::run's objects in its order and its frame loop, minus the camera's input.
struct HostedApp
{
    ScopedModelOverride model;
    Kataglyphis::RenderSettings settings;
    Kataglyphis::RendererFeedback feedback;
    std::vector<std::string> restarts;
    std::unique_ptr<Kataglyphis::Frontend::Window> window =
      std::make_unique<Kataglyphis::Frontend::Window>(WINDOW_WIDTH, WINDOW_HEIGHT);
    std::unique_ptr<Kataglyphis::Scene> scene = std::make_unique<Kataglyphis::Scene>();
    std::unique_ptr<Kataglyphis::Frontend::GUI> gui =
      std::make_unique<Kataglyphis::Frontend::GUI>(window.get(), settings, feedback);
    std::unique_ptr<Camera> camera = std::make_unique<Camera>();
    std::unique_ptr<RendererHost> host;

    explicit HostedApp(const std::string &model_path) : model(model_path.c_str())
    {
        gui->setOverlayVisible(false);
        // What a renderer gathers over its frames starts anew with it, so a picture to compare has none of it.
        settings.renderer.temporal_aa = false;
        settings.renderer.auto_exposure = false;
        settings.renderer.vsync = false;
        settings.renderer.rasterizationMode = RasterizationMode::Forward;
        host = std::make_unique<RendererHost>(
          window.get(), scene.get(), camera.get(), gui.get(), settings, feedback, [this](const std::string &entry) {
              restarts.push_back(entry);
              return true;
          });
        settle();
    }

    [[nodiscard]] Kataglyphis::VulkanRenderer &renderer() { return host->renderer(); }
    [[nodiscard]] std::string entry() { return renderer().sharedDevice()->adapter().relaunchName; }

    void frame()
    {
        glfwPollEvents();
        Kataglyphis::TestSupport::renderEditorFrame(*gui, renderer(), scene.get(), camera.get(), settings, feedback);
        host->update();
    }

    // Until no move, no load and no bake is on its way, and then a few frames more.
    void settle()
    {
        const auto busy = [this] {
            const bool bakes = settings.scene.sky_visibility_enabled && scene->getModelCount() == 1U;
            return host->isMoving() || scene->isModelLoadPending() || (bakes && !renderer().hasSkyVisibility());
        };
        int frames = 0;
        while (host->hasRenderer() && busy() && frames++ < MAX_MOVE_FRAMES) { frame(); }
        if (!host->hasRenderer()) { return; }
        EXPECT_FALSE(busy()) << "still moving, loading or baking after " << frames << " frames";
        for (int i = 0; i < WARMUP_FRAMES; ++i) { frame(); }
    }

    void moveTo(const std::string &label)
    {
        host->useAdapter(label);
        settle();
    }

    [[nodiscard]] Picture picture()
    {
        Picture taken;
        renderer().requestFrameCapture();
        frame();
        taken.rgba = renderer().takeCapturedFrame(taken.width, taken.height);
        return taken;
    }

    // Every mode the adapter has, since each hangs on other resources of the device.
    [[nodiscard]] std::vector<Picture> pictures()
    {
        std::vector<Picture> all;
        const auto draw = [&](RasterizationMode path, bool traced) {
            settings.renderer.rasterizationMode = path;
            settings.renderer.raytracing = traced;
            for (int i = 0; i < SETTLE_FRAMES; ++i) { frame(); }
            all.push_back(picture());
        };
        draw(RasterizationMode::Deferred, false);
        if (renderer().supportsHardwareRaytracing()) { draw(RasterizationMode::Forward, true); }
        draw(RasterizationMode::Forward, false);
        return all;
    }
};

// Refuses the next swapchains, on whichever device asks: a device that becomes current reloads the dispatcher.
class RefusedSwapchains final : public Kataglyphis::debug::ObjectNameObserver
{
  public:
    explicit RefusedSwapchains(int count) : observer(this)
    {
        left = count;
        hook();
    }
    RefusedSwapchains(const RefusedSwapchains &) = delete;
    RefusedSwapchains &operator=(const RefusedSwapchains &) = delete;
    RefusedSwapchains(RefusedSwapchains &&) = delete;
    RefusedSwapchains &operator=(RefusedSwapchains &&) = delete;
    ~RefusedSwapchains() override
    {
        PFN_vkCreateSwapchainKHR &slot = VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateSwapchainKHR;
        if (slot == &refuse) { slot = real; }
    }

    void deviceLoaded(vk::Device /*device*/) override { hook(); }
    void objectNamed(vk::ObjectType /*type*/, std::uint64_t /*handle*/, const char * /*name*/) override {}

  private:
    static void hook()
    {
        PFN_vkCreateSwapchainKHR &slot = VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateSwapchainKHR;
        if (slot != &refuse) { real = std::exchange(slot, &refuse); }
    }
    static VKAPI_ATTR VkResult VKAPI_CALL refuse(VkDevice device,
      const VkSwapchainCreateInfoKHR *info,
      const VkAllocationCallbacks *allocator,
      VkSwapchainKHR *swapchain)
    {
        if (left > 0) {
            --left;
            return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
        }
        return real(device, info, allocator, swapchain);
    }

    inline static PFN_vkCreateSwapchainKHR real = nullptr;
    inline static int left = 0;
    Kataglyphis::debug::ScopedObjectNameObserver observer;
};

std::string movingParts() { return Kataglyphis::TestSupport::oxidantGltfFixture("moving_parts.gltf"); }

// Values a landed load would replace, so a move that loads the scene anew shows.
void editEverything(HostedApp &app)
{
    app.settings.scene.animation = Kataglyphis::AnimationClock{ .clip = 0, .playing = false, .timeS = 0.6F };
    app.settings.scene.model_position[0] = 0.4F;
    app.settings.scene.model_rotation[1] = 25.0F;
    app.settings.scene.model_transform_changed = true;
    app.settings.scene.shadow_distance = 37.0F;
    app.settings.scene.camera_fov = 52.0F;
    app.settings.renderer.exposure_ev = 0.75F;
    Kataglyphis::CameraPose pose = app.camera->pose(app.settings.scene.shadow_distance);
    pose.eye += glm::vec3(0.5F, 0.25F, 0.0F);
    app.camera->apply_pose(pose);
    app.settle();
}

}// namespace

TEST(Integration, AMoveToAnotherDeviceKeepsThePictureToTheBit)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    ASSERT_EQ(app->scene->getModelCount(), 1U) << "the fixture did not load";
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    editEverything(*app);
    const std::vector<Picture> before = app->pictures();
    ASSERT_FALSE(before.front().rgba.empty());
    ASSERT_EQ(app->pictures(), before) << "the picture does not stand still, so it cannot show what a move changed";
    const glm::mat4 view = app->camera->calculate_viewmatrix();
    const glm::mat4 place = app->scene->getModelMatrix(0);
    ASSERT_NE(place, glm::mat4(1.0F)) << "the edited transform never reached the model";

    const ScopedValidationErrorCounter errors;
    // Twice: the second move leaves a device that a move made.
    for (int move = 0; move < 2; ++move) {
        SCOPED_TRACE("move " + std::to_string(move));
        const std::weak_ptr<Kataglyphis::VulkanDevice> old_device = app->renderer().deviceLifetime();
        app->moveTo(app->entry());
        ASSERT_TRUE(app->host->hasRenderer());
        EXPECT_TRUE(old_device.expired()) << "something still holds the device that was left";
        EXPECT_EQ(app->scene->getModelCount(), 1U) << "the scene did not come back";
        EXPECT_EQ(app->scene->getModelMatrix(0), place);
        EXPECT_EQ(app->camera->calculate_viewmatrix(), view) << "the scene's return moved the camera";
        EXPECT_FLOAT_EQ(app->settings.scene.animation.timeS, 0.6F);
        EXPECT_FLOAT_EQ(app->settings.scene.shadow_distance, 37.0F);
        EXPECT_FLOAT_EQ(app->settings.scene.camera_fov, 52.0F);
        EXPECT_FLOAT_EQ(app->settings.scene.model_position[0], 0.4F);
        EXPECT_FLOAT_EQ(app->settings.renderer.exposure_ev, 0.75F);
        EXPECT_EQ(app->feedback.animationClips.size(), 2U) << "the inspector lost the scene's clips";
        EXPECT_TRUE(app->feedback.notice.empty()) << app->feedback.notice;
        EXPECT_EQ(app->pictures(), before) << "the picture on the new device is another one";
    }
    EXPECT_TRUE(app->restarts.empty());

    const std::weak_ptr<Kataglyphis::VulkanDevice> last_device = app->renderer().deviceLifetime();
    app.reset();
    EXPECT_TRUE(last_device.expired()) << "the device outlived the program's objects";
    // The layer names every object a destroyed device still had, and VMA asserts on an allocation it still holds.
    EXPECT_EQ(errors.errorCount(), 0) << "a move or a teardown logged an error";
}

// A host with one device moves to that one. Each device draws its own pixels, so only a return gives the same picture.
TEST(Integration, AMoveToEveryAdapterAndBackKeepsTheSceneAndThePicture)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    ASSERT_EQ(app->scene->getModelCount(), 1U) << "the fixture did not load";
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    editEverything(*app);
    const std::string home = app->entry();
    const std::vector<Picture> before = app->pictures();
    const glm::mat4 view = app->camera->calculate_viewmatrix();
    const glm::mat4 place = app->scene->getModelMatrix(0);
    std::vector<std::string> away;
    for (const auto &entry : app->renderer().sharedDevice()->adapters()) {
        if (entry.usable() && entry.relaunchName != home) { away.push_back(entry.relaunchName); }
    }
    GTEST_LOG_(INFO) << home << " and " << away.size() << " other usable adapter(s)";

    const ScopedValidationErrorCounter errors;
    for (const std::string &other : away) {
        SCOPED_TRACE(other);
        // Under way, so the clip's clock and its pose come along.
        app->settings.scene.animation.playing = true;
        for (int i = 0; i < SETTLE_FRAMES; ++i) { app->frame(); }
        app->moveTo(other);
        ASSERT_TRUE(app->host->hasRenderer());
        EXPECT_EQ(app->entry(), other) << "the frames still come from the old device";
        EXPECT_TRUE(app->settings.scene.animation.playing);
        EXPECT_EQ(app->scene->getModelCount(), 1U) << "the scene did not come along";
        EXPECT_EQ(app->scene->getModelMatrix(0), place);
        EXPECT_EQ(app->camera->calculate_viewmatrix(), view);
        EXPECT_FLOAT_EQ(app->settings.renderer.exposure_ev, 0.75F);
        const Picture there = app->picture();
        EXPECT_TRUE(std::ranges::any_of(there.rgba, [&](std::uint8_t byte) { return byte != there.rgba.front(); }))
          << "the other device shows nothing";
    }
    app->moveTo(home);
    ASSERT_TRUE(app->host->hasRenderer());
    EXPECT_EQ(app->entry(), home);
    app->settings.scene.animation.playing = false;
    app->settings.scene.animation.timeS = 0.6F;
    app->settle();
    EXPECT_EQ(app->pictures(), before) << "the way back changed the picture";
    EXPECT_TRUE(app->restarts.empty()) << "a move fell back to a restart";
    EXPECT_TRUE(app->feedback.notice.empty()) << app->feedback.notice;
    EXPECT_EQ(errors.errorCount(), 0);
}

TEST(Integration, AMoveBringsEveryModelBackToItsPlace)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(SHADOW_RIG_MODEL);
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    const std::vector<Picture> alone = app->pictures();
    const glm::mat4 place = glm::translate(glm::mat4(1.0F), glm::vec3(0.5F, 1.0F, 0.0F));
    ASSERT_TRUE(app->renderer().addModel(TWO_PRIMITIVE_MODEL, place).has_value());
    app->settle();
    const std::vector<Picture> before = app->pictures();
    ASSERT_NE(before, alone) << "the second model is out of the picture, so its loss would not show";

    const ScopedValidationErrorCounter errors;
    app->moveTo(app->entry());
    ASSERT_EQ(app->scene->getModelCount(), 2U);
    EXPECT_EQ(app->scene->getModelMatrix(1), place);
    EXPECT_EQ(app->pictures(), before);
    EXPECT_EQ(errors.errorCount(), 0);
}

// The editor's context outlives the device, so its fonts have to reach the new one.
TEST(Integration, AMoveKeepsTheEditor)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    // Inside the SCENE dock, whose rows show neither a time nor a frame count.
    const auto dock = [](const Picture &picture) {
        std::vector<std::uint8_t> pixels;
        for (std::uint32_t y = picture.height / 10U; y < picture.height * 9U / 20U; ++y) {
            const auto row = picture.rgba.begin() + static_cast<std::ptrdiff_t>(y) * picture.width * 4;
            pixels.insert(pixels.end(), row + picture.width / 50U * 4U, row + picture.width / 10U * 4U);
        }
        return pixels;
    };
    const std::vector<std::uint8_t> hidden = dock(app->picture());
    app->gui->setOverlayVisible(true);
    app->settle();
    const std::vector<std::uint8_t> before = dock(app->picture());
    ASSERT_NE(before, hidden) << "the editor does not draw in the compared rows";
    ASSERT_EQ(dock(app->picture()), before) << "the compared rows do not stand still";

    const ScopedValidationErrorCounter errors;
    app->moveTo(app->entry());
    EXPECT_EQ(dock(app->picture()), before) << "the editor lost its text or its state";
    EXPECT_EQ(errors.errorCount(), 0);
}

// The renderer that goes held them, and only the first one was told their folder.
TEST(Integration, AMoveKeepsTheSavedViewsAndTheFlight)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("adapter-switch-views");
    ASSERT_FALSE(dir.path().empty());
    auto app = std::make_unique<HostedApp>(movingParts());
    app->renderer().keepViewsIn(dir.path());
    const auto ask = [&app](Kataglyphis::ViewAction action) {
        app->settings.scene.view_request = { .action = action, .row = 0 };
        app->frame();
    };
    ask(Kataglyphis::ViewAction::Save);
    app->camera->set_camera_position(app->camera->get_camera_position() + glm::vec3(1.0F, 0.5F, 0.0F));
    ask(Kataglyphis::ViewAction::Save);
    ask(Kataglyphis::ViewAction::ToggleFlight);
    ASSERT_EQ(app->feedback.savedViews.size(), 2U);
    ASSERT_TRUE(app->feedback.fliesThroughViews);

    app->moveTo(app->entry());
    ASSERT_TRUE(app->host->hasRenderer());
    EXPECT_TRUE(app->feedback.fliesThroughViews) << "the move ended the flight";
    ask(Kataglyphis::ViewAction::Save);
    EXPECT_EQ(app->feedback.savedViews.size(), 3U) << "the new renderer does not hold the views saved before";
}

// Their buffers, sets and pipelines hang on the device, and the rays on structures built from the scene that came back.
TEST(Integration, AMoveTracesTheShadowsAndAoOnTheNewDeviceToo)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(SHADOW_RIG_MODEL);
    if (!app->renderer().supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    app->settings.renderer.rasterizationMode = RasterizationMode::Deferred;
    app->settings.renderer.traced_shadows = true;
    app->settings.renderer.traced_ao = true;
    app->settings.scene.shadows_enabled = true;
    app->settle();
    const vk::DeviceSize traced = app->renderer().sceneTargetFootprint().tracedOcclusionBytes;
    ASSERT_GT(traced, 0U) << "the frame traces nothing that a move could lose";

    const ScopedValidationErrorCounter errors;
    app->moveTo(app->entry());
    ASSERT_TRUE(app->host->hasRenderer());
    EXPECT_EQ(app->renderer().sceneTargetFootprint().tracedOcclusionBytes, traced) << "the new renderer traces nothing";
    EXPECT_TRUE(app->feedback.offersTracedOcclusion);
    app.reset();
    EXPECT_EQ(errors.errorCount(), 0);
}

TEST(Integration, ARefusedAdapterLeavesTheRendererAsItWas)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    const std::vector<Picture> before = app->pictures();
    const Kataglyphis::VulkanRenderer *const drawing = &app->renderer();
    const std::string entry = app->entry();

    const ScopedValidationErrorCounter errors;
    app->moveTo("Radeon Graphics (Vulkan)");
    EXPECT_EQ(app->feedback.notice, "Could not switch to Radeon Graphics (Vulkan): it is not listed any more");
    EXPECT_EQ(app->feedback.noticeKind, NoticeKind::Error);
    EXPECT_EQ(&app->renderer(), drawing);
    {
        const ScopedDispatchFault fault(DispatchFault::CreateDevice, 1, VK_ERROR_INITIALIZATION_FAILED);
        app->moveTo(entry);
        EXPECT_EQ(fault.calls(), 1);
    }
    EXPECT_EQ(app->feedback.notice,
      "Could not switch to " + entry + ": Failed to create a logical device: ErrorInitializationFailed");
    EXPECT_EQ(&app->renderer(), drawing);
    EXPECT_EQ(app->pictures(), before) << "a refusal changed what the old adapter draws";
    // One line for each refusal, and nothing from the layer.
    EXPECT_EQ(errors.errorCount(), 2);

    app->moveTo(entry);
    EXPECT_TRUE(app->feedback.notice.empty()) << "a refusal blocks the next move: " << app->feedback.notice;
    EXPECT_EQ(app->pictures(), before);
    EXPECT_EQ(errors.errorCount(), 2);
}

TEST(Integration, AFileThatIsGoneRefusesTheMoveBeforeTheSceneIsLeft)
{
    SKIP_WITHOUT_GPU();

    const std::optional<GltfVariant> copy =
      GltfVariant::create(movingParts(), "adapter_switch.gltf", [](nlohmann::json &) {});
    ASSERT_TRUE(copy.has_value());
    auto app = std::make_unique<HostedApp>(copy->string());
    ASSERT_EQ(app->scene->getModelCount(), 1U);
    const Kataglyphis::VulkanRenderer *const drawing = &app->renderer();
    const std::string entry = app->entry();
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(copy->path(), error)) << error.message();

    app->moveTo(entry);
    EXPECT_TRUE(app->feedback.notice.starts_with("Could not switch to " + entry + ": ")) << app->feedback.notice;
    EXPECT_NE(app->feedback.notice.find("could not be read again"), std::string::npos) << app->feedback.notice;
    EXPECT_EQ(&app->renderer(), drawing);
    EXPECT_EQ(app->scene->getModelCount(), 1U) << "the refused move emptied the scene";
}

TEST(Integration, AWindowThatRefusesTheNewSwapchainReturnsToTheOldAdapter)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    editEverything(*app);
    const std::vector<Picture> before = app->pictures();
    const std::weak_ptr<Kataglyphis::VulkanDevice> old_device = app->renderer().deviceLifetime();
    const std::string entry = app->entry();

    const ScopedValidationErrorCounter errors;
    {
        const RefusedSwapchains refused(1);
        app->moveTo(entry);
    }
    ASSERT_TRUE(app->host->hasRenderer());
    EXPECT_EQ(app->renderer().deviceLifetime().lock(), old_device.lock()) << "it did not return to the old device";
    EXPECT_EQ(app->feedback.notice,
      "Could not switch to " + entry + ": the window gave it no swapchain: ErrorNativeWindowInUseKHR");
    EXPECT_EQ(app->feedback.noticeKind, NoticeKind::Error);
    EXPECT_EQ(app->pictures(), before) << "the old adapter came back with another picture";
    EXPECT_TRUE(app->restarts.empty());
    app.reset();
    EXPECT_EQ(errors.errorCount(), 1) << "more than the refusal's own line";
}

TEST(Integration, NoSwapchainOnEitherAdapterEndsTheRunForARestartOnTheOldOne)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    const std::string entry = app->entry();
    const std::weak_ptr<Kataglyphis::VulkanDevice> old_device = app->renderer().deviceLifetime();

    const ScopedValidationErrorCounter errors;
    {
        const RefusedSwapchains refused(2);
        app->moveTo(entry);
    }
    EXPECT_FALSE(app->host->hasRenderer());
    EXPECT_EQ(app->host->restartAdapter(), entry) << "App::run hands main nothing to restart on";
    EXPECT_EQ(glfwWindowShouldClose(app->window->get_window()), GLFW_TRUE) << "App::run's loop would go on";
    EXPECT_EQ(app->host->exitCode(), EXIT_SUCCESS) << "a restart is no failed run";
    EXPECT_TRUE(old_device.expired());
    // Main restarts once this process is down; the host's own callback is for a failure that ends it at once.
    EXPECT_TRUE(app->restarts.empty());
    app.reset();
    EXPECT_EQ(errors.errorCount(), 2) << "more than the two refusals' own lines";
}

// deviceLossSuite.cpp holds what the renderer does at a loss; this is the host's answer to it.
TEST(Integration, ALostDeviceIsBuiltAgainOnceAndASecondLossEndsTheRun)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    SKIP_WITHOUT_FRAME_CAPTURE(app->renderer());
    editEverything(*app);
    const std::vector<Picture> before = app->pictures();
    const glm::mat4 view = app->camera->calculate_viewmatrix();
    const std::weak_ptr<Kataglyphis::VulkanDevice> lost_device = app->renderer().deviceLifetime();

    const ScopedValidationErrorCounter errors("ERROR: [");
    app->renderer().simulateDeviceLossForTesting();
    app->frame();
    ASSERT_TRUE(app->host->hasRenderer());
    EXPECT_FALSE(app->renderer().hasDeviceLost());
    EXPECT_TRUE(lost_device.expired()) << "something still holds the lost device";
    EXPECT_EQ(glfwWindowShouldClose(app->window->get_window()), GLFW_FALSE) << "App::run's loop would end";
    app->settle();
    EXPECT_EQ(app->feedback.notice, "The graphics device was lost and is built again");
    EXPECT_EQ(app->camera->calculate_viewmatrix(), view);
    EXPECT_EQ(app->pictures(), before) << "the picture on the new device is another one";
    EXPECT_EQ(app->host->exitCode(), EXIT_SUCCESS);

    // What lost the first device is still there, so a third would only be lost as well.
    app->renderer().simulateDeviceLossForTesting();
    app->frame();
    EXPECT_TRUE(app->renderer().hasDeviceLost());
    EXPECT_EQ(glfwWindowShouldClose(app->window->get_window()), GLFW_TRUE);
    EXPECT_EQ(app->host->exitCode(), EXIT_FAILURE);
    app.reset();
    EXPECT_EQ(errors.errorCount(), 0) << "the rebuild or a teardown logged a validation error";
}

TEST(Integration, ALostDeviceThatCannotBeBuiltAgainEndsTheRunAsAFailure)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    const ScopedValidationErrorCounter errors("ERROR: [");
    app->renderer().simulateDeviceLossForTesting();
    {
        const ScopedDispatchFault fault(DispatchFault::CreateDevice, 1, VK_ERROR_DEVICE_LOST);
        app->frame();
        EXPECT_EQ(fault.calls(), 1);
    }
    EXPECT_FALSE(app->host->hasRenderer());
    EXPECT_EQ(glfwWindowShouldClose(app->window->get_window()), GLFW_TRUE) << "App::run's loop would go on";
    EXPECT_EQ(app->host->exitCode(), EXIT_FAILURE);
    EXPECT_TRUE(app->host->restartAdapter().empty()) << "a lost device is no reason to start the program again";
    app.reset();
    EXPECT_EQ(errors.errorCount(), 0);
}

// A closing window stays closed: the loss is no reason to bring it back.
TEST(Integration, ALossWhileTheWindowClosesEndsTheRun)
{
    SKIP_WITHOUT_GPU();

    auto app = std::make_unique<HostedApp>(movingParts());
    glfwSetWindowShouldClose(app->window->get_window(), GLFW_TRUE);
    app->renderer().simulateDeviceLossForTesting();
    app->frame();
    EXPECT_TRUE(app->renderer().hasDeviceLost()) << "the device was built again for a window that closes";
    EXPECT_EQ(glfwWindowShouldClose(app->window->get_window()), GLFW_TRUE);
    EXPECT_EQ(app->host->exitCode(), EXIT_FAILURE);
}
