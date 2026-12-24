module;

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <vulkan/vulkan.hpp>

#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include "spdlog/spdlog.h"

#include "app/AppExitCode.hpp"
#include "common/FatalHandler.hpp"
#include "scene/TextureFit.hpp"

module kataglyphis.vulkan.renderer_host;

import kataglyphis.vulkan.adapter_choices;
import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui;
import kataglyphis.vulkan.gui_renderer_shared_vars;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.swapchain;
import kataglyphis.vulkan.window;

namespace Kataglyphis {

using VulkanRendererInternals::FrontendShared::NoticeKind;

RendererHost::RendererHost(Frontend::Window *in_window,
  Scene *in_scene,
  Camera *in_camera,
  Frontend::GUI *in_gui,
  RenderSettings &in_settings,
  RendererFeedback &in_feedback,
  Restart in_restart)
  : window(in_window), scene(in_scene), camera(in_camera), gui(in_gui), settings(in_settings), feedback(in_feedback),
    restart(std::move(in_restart)), current(std::make_unique<VulkanRenderer>(window, scene, camera, settings, feedback))
{ attachEditor(); }

RendererHost::~RendererHost() { release(std::move(next)); }

void RendererHost::attachEditor()
{
    gui->initializeVulkanContext(
      current->sharedDevice(), current->vulkanInstance(), current->editorFormat(), current->swapChainImageCount());
    gui->setUserSelectionForRRT(current->supportsHardwareRaytracing());
}

int RendererHost::exitCode() const
{ return appExitCode(deviceLost || (current && current->hasDeviceLost()), current && current->hasFatalFrameError()); }

void RendererHost::letGoOfTheDevice()
{
    current.reset();
    gui->detachRenderer();
    scene->releaseDevice();
}

NamedDevice RendererHost::makeDevice(const std::shared_ptr<VulkanInstance> &instance,
  const std::string &entryLabel) const
{
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (const VkResult result =
          glfwCreateWindowSurface(instance->getVulkanInstance(), window->get_window(), nullptr, &surface);
      result != VK_SUCCESS) {
        return { .device = nullptr, .refusal = "the window gave it no surface: " + vk::to_string(vk::Result(result)) };
    }
    return VulkanDevice::createOn(instance, vk::SurfaceKHR(surface), entryLabel);
}

void RendererHost::release(std::shared_ptr<VulkanDevice> device)
{
    if (!device) { return; }
    device->makeCurrent();
    device.reset();
    if (current) { current->sharedDevice()->makeCurrent(); }
}

ScopedFatalHandler RendererHost::restartOnFatal(const std::string &entryLabel) const
{
    return ScopedFatalHandler([this, entryLabel] {
        if (restart) { restart(entryLabel); }
    });
}

void RendererHost::refuse(std::string_view entryLabel, std::string_view reason)
{
    const std::string text = adapterRefusedText(entryLabel, reason);
    spdlog::error(text);
    if (current) { current->setNotice(text, NoticeKind::Error); }
}

void RendererHost::useAdapter(const std::string &entryLabel)
{
    if (!current) { return; }
    release(std::move(next));

    const std::shared_ptr<VulkanDevice> in_use = current->sharedDevice();
    const ScopedFatalHandler fatal = restartOnFatal(in_use->adapterEntry());
    NamedDevice made = makeDevice(in_use->getInstance(), entryLabel);
    // The renderer in use draws until the scene's files are read for the new device.
    in_use->makeCurrent();
    if (!made.device) {
        refuse(entryLabel, made.refusal);
        return;
    }
    next = std::move(made.device);
    spdlog::info("Moving from {} to {}", in_use->adapterEntry(), next->adapterEntry());
    current->setNotice("Switching to " + next->adapterEntry(), NoticeKind::Hint);
}

void RendererHost::update()
{
    if (!current) { return; }
    if (current->hasDeviceLost()) {
        recoverFromDeviceLoss();
        return;
    }
    if (framesSinceLoss < kFramesBetweenLosses) { ++framesSinceLoss; }
    if (const std::string asked = gui->takeAdapterRequest(); !asked.empty()) { useAdapter(asked); }
    // A load lands on the device it was started on before the scene leaves it.
    if (!next || current->hasFatalFrameError() || scene->isModelLoadPending()) { return; }

    switch (scene->prepareRestore(next->getBlockSupport())) {
    case RestoreState::Parsing:
        return;
    case RestoreState::Failed: {
        const ModelLoadFailure failure = scene->restoreFailure();
        scene->cancelRestore();
        refuse(next->adapterEntry(), failure.modelPath + " could not be read again: " + failure.error);
        release(std::move(next));
        return;
    }
    case RestoreState::Ready:
        break;
    }

    if (!minimized()) { move(); }
}

bool RendererHost::minimized() const
{
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window->get_window(), &width, &height);
    return width == 0 || height == 0;
}

std::string RendererHost::buildOn(const std::shared_ptr<VulkanDevice> &device)
{
    device->makeCurrent();
    RendererTarget target{ .device = device, .swapchain = {} };
    if (const vk::Result result =
          target.swapchain.create(device, window, device->getSurface(), settings.renderer.vsync, settings.renderer.hdr);
      result != vk::Result::eSuccess) {
        return "the window gave it no swapchain: " + vk::to_string(result);
    }
    current = std::make_unique<VulkanRenderer>(window, scene, camera, settings, feedback, std::move(target));
    attachEditor();
    return {};
}

void RendererHost::move()
{
    std::shared_ptr<VulkanDevice> old_device = current->sharedDevice();
    std::shared_ptr<VulkanDevice> new_device = std::move(next);
    const std::string old_entry = old_device->adapterEntry();
    const std::string new_entry = new_device->adapterEntry();
    const ScopedFatalHandler fatal = restartOnFatal(old_entry);

    // A window holds one swapchain at a time, so the old renderer goes first; its device stays as the way back.
    letGoOfTheDevice();

    const std::string refusal = buildOn(new_device);
    if (refusal.empty()) {
        release(std::move(old_device));
        current->setNotice({}, NoticeKind::Hint);
        spdlog::info("Drawing on {}", new_entry);
        return;
    }
    release(std::move(new_device));
    if (const std::string lost = buildOn(old_device); !lost.empty()) {
        spdlog::error("Could not return to {}: {}", old_entry, lost);
        restartEntry = old_entry;
        glfwSetWindowShouldClose(window->get_window(), GLFW_TRUE);
    }
    refuse(new_entry, refusal);
}

void RendererHost::recoverFromDeviceLoss()
{
    // Somebody closed the window as well, or the last loss was a moment ago: the run ends as a failed one.
    if (!current->closedTheWindow() || framesSinceLoss < kFramesBetweenLosses) { return; }
    glfwSetWindowShouldClose(window->get_window(), GLFW_FALSE);
    while (minimized() && !window->get_should_close()) { glfwWaitEvents(); }
    if (window->get_should_close()) { return; }
    framesSinceLoss = 0;
    release(std::move(next));
    const std::string entry = current->sharedDevice()->adapterEntry();
    const std::shared_ptr<VulkanInstance> instance = current->sharedDevice()->getInstance();
    letGoOfTheDevice();

    const NamedDevice made = makeDevice(instance, entry);
    const std::string refusal = made.device ? buildOn(made.device) : made.refusal;
    if (!refusal.empty()) {
        spdlog::error("The lost device on {} could not be built again: {}", entry, refusal);
        deviceLost = true;
        glfwSetWindowShouldClose(window->get_window(), GLFW_TRUE);
        return;
    }
    spdlog::warn("The device on {} was lost and is built again", entry);
    current->setNotice("The graphics device was lost and is built again", NoticeKind::Hint);
}

}// namespace Kataglyphis
