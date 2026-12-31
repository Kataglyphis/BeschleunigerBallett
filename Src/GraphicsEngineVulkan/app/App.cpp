module;

#include <cstdlib>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <format>
#include <memory>
#include <optional>
#include <string>
#include <tuple>

#include <vulkan/vulkan.hpp>

#include "spdlog/spdlog.h"

#include "app/EditorFrame.hpp"
#include "common/SavedViews.hpp"
#include "renderer/Particles.hpp"

module kataglyphis.vulkan.app;

import kataglyphis.shared.frontend.frame_input;

import kataglyphis.vulkan.animation_clock;
import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.gui;
import kataglyphis.vulkan.quality_preset;
import kataglyphis.vulkan.render_scale;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.renderer_host;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.user_settings;
import kataglyphis.vulkan.window;

Kataglyphis::App::App() = default;

auto Kataglyphis::App::run(const AppOptions &options) -> AppOutcome
{
    // Room for the editor's docks around the scene; Window scales it to the monitor and keeps it on screen.
    int const window_width = 1600;
    int const window_height = 900;

    float delta_time = 0.0F;
    double last_time = 0.0;

    std::unique_ptr<Kataglyphis::Frontend::Window> const window =
      std::make_unique<Kataglyphis::Frontend::Window>(window_width, window_height, true);

    if (!window->is_valid()) {
        spdlog::critical("Window creation failed, aborting startup!");
        return AppOutcome{ .exitCode = EXIT_FAILURE };
    }

    // The editor writes the settings and shows the feedback; the renderer reads one and fills the other per frame.
    Kataglyphis::RenderSettings settings;
    Kataglyphis::RendererFeedback feedback;

    // The environment's loader options are read here once; the loaders themselves read none.
    std::unique_ptr<Scene> const scene =
      std::make_unique<Scene>(gltfLoadOptionsFromEnvironment(), options.startupModel);
    std::unique_ptr<Kataglyphis::Frontend::GUI> const gui =
      std::make_unique<Kataglyphis::Frontend::GUI>(window.get(), settings, feedback);
    std::unique_ptr<Camera> const camera = std::make_unique<Camera>();

    // The file the Rust viewer keeps them in too.
    Kataglyphis::UserPreferences preferences{ Kataglyphis::userSettingsFolder() };
    // The renderer's constructor begins the start-up scene's load, before the kept settings go on screen.
    scene->setLevelChains(options.takeUserDefaults && preferences.wantLevelsOfDetail());

    // Declared last, so destroyed first: it drains the GPU, and the scene and GUI keep the device alive past it.
    Kataglyphis::RendererHost renderer_host{
        window.get(), scene.get(), camera.get(), gui.get(), settings, feedback, options.restart
    };
    renderer_host.renderer().setNotice(options.startupNotice);
    // Below the working directory, as the screenshots and as the Rust viewer keeps them; a move takes them along.
    renderer_host.renderer().keepViewsIn("views");
    if (options.startupView.has_value()) { renderer_host.renderer().startAtView(*options.startupView); }
    // Rust's viewer starts at the preset its adapter's class gets natively, so this one does too; a move keeps it.
    {
        // Its own scope: a reference held past it would keep the device alive through a move.
        const std::shared_ptr<Kataglyphis::VulkanDevice> device = renderer_host.renderer().sharedDevice();
        std::ignore = Kataglyphis::applyStartupQualityPreset(
          device->adapters(), device->adapterInUse(), settings.renderer, settings.scene);
    }
    // The kept settings go over the preset.
    Kataglyphis::startWithPreferences(preferences, options.takeUserDefaults, settings, *gui, renderer_host.renderer());
    // The app steers the scale, as Rust's does; the renderer only reads it.
    Kataglyphis::AutoRenderScale auto_render_scale;

    while (!window->get_should_close()) {
        // The host puts another in its place between two frames, so each frame asks for it.
        Kataglyphis::VulkanRenderer &vulkan_renderer = renderer_host.renderer();

        // poll all events incoming from user
        glfwPollEvents();

        Kataglyphis::Frontend::update_frame_timing(delta_time, last_time);

        // A spin restarts the path tracer's mean every frame, so path tracing stops it as Rust does.
        if (settings.renderer.pathTracing) { camera->set_auto_orbit(false); }
        // handle events for the camera
        Kataglyphis::Frontend::process_camera_input(window.get(), camera.get(), delta_time);

        //// retrieve updates from the UI
        Kataglyphis::renderEditor(*gui, *scene, *camera, *window);
        Kataglyphis::keepPreferences(preferences, settings, *gui, vulkan_renderer);
        // After the editor, so a clip picked or a time dragged this frame is what plays on.
        settings.scene.animation =
          Kataglyphis::advancedClock(settings.scene.animation, feedback.animationClips, delta_time);
        Kataglyphis::VulkanRendererInternals::advanceParticles(settings.particles, delta_time);

        // Then update Scene/Renderer state with the NEW settings
        vulkan_renderer.updateStateDueToUserInput(settings, feedback);
        Kataglyphis::applyRendererFeedback(settings, feedback);
        settings.time_seconds = glfwGetTime();
        vulkan_renderer.updateUniforms(scene.get(), camera.get(), settings);

        // Finally draw the frame with the updated state
        vulkan_renderer.drawFrame(settings, feedback);

        // The next frame's updateStateDueToUserInput resizes the scene targets to a new scale.
        if (const std::optional<float> scale = auto_render_scale.update(
              settings.renderer, feedback, vulkan_renderer.isModelLoadPending(), settings.time_seconds);
          scale.has_value()) {
            settings.renderer.render_scale = *scale;
        }

        // Last: the editor's Use moves the program to another adapter while no frame is open.
        renderer_host.update();
    }

    // Main starts the new process once this one has torn down and written its pipeline cache.
    return AppOutcome{ .exitCode = renderer_host.exitCode(), .restartAdapter = renderer_host.restartAdapter() };
}

Kataglyphis::App::~App() = default;
