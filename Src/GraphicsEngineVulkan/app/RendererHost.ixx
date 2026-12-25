module;

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "common/FatalHandler.hpp"
#include "common/SavedViews.hpp"

export module kataglyphis.vulkan.renderer_host;

import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.window;

export namespace Kataglyphis {
/// Owns the renderer; a move destroys it and builds the next on another adapter for the same scene and settings.
class RendererHost
{
  public:
    /// Starts the program again on the adapter with this relaunch name; false when that failed.
    using Restart = std::function<bool(const std::string &)>;

    /// All of them outlive the host. `restart` runs only when a renderer's build fails past any way back.
    RendererHost(Frontend::Window *window,
      Scene *scene,
      Camera *camera,
      Frontend::GUI *gui,
      RenderSettings &settings,
      RendererFeedback &feedback,
      Restart restart = {});
    RendererHost(const RendererHost &) = delete;
    RendererHost &operator=(const RendererHost &) = delete;
    RendererHost(RendererHost &&) = delete;
    RendererHost &operator=(RendererHost &&) = delete;
    ~RendererHost();

    /// The one that draws now; update() may put another in its place, so keep no reference across it.
    [[nodiscard]] VulkanRenderer &renderer() { return *current; }
    /// False once neither the new adapter nor the old one could draw to the window, which is closed then.
    [[nodiscard]] bool hasRenderer() const { return current != nullptr; }

    /// A second loss within so many frames of the first ends the run, as whatever caused it is still there.
    static constexpr int kFramesBetweenLosses = 600;

    /// Between two frames: starts what the editor's Use asked for, and moves once the scene's files are read.
    void update();
    /// Makes a device on the adapter with this relaunch name; a refusal goes to the status bar and changes nothing.
    void useAdapter(const std::string &relaunchName);
    /// A device waits for the scene's files, while the renderer in use draws on.
    [[nodiscard]] bool isMoving() const { return next != nullptr; }

    /// The adapter to start the program again on, by its relaunch name, since no renderer is left; empty for none.
    [[nodiscard]] const std::string &restartAdapter() const { return restartEntry; }
    [[nodiscard]] int exitCode() const;

  private:
    // Why there is no renderer on the device; empty once there is one.
    [[nodiscard]] std::string buildOn(const std::shared_ptr<VulkanDevice> &device);
    void move();
    // The run goes on with a new device on the same adapter; else it ends as a failed one.
    void recoverFromDeviceLoss();
    // Frees all that lives on the renderer's device but the device, which the caller may still hold.
    void letGoOfTheDevice();
    [[nodiscard]] NamedDevice makeDevice(const std::shared_ptr<VulkanInstance> &instance,
      const std::string &relaunchName) const;
    void refuse(std::string_view adapter, std::string_view reason);
    // A minimized window has no swapchain to give.
    [[nodiscard]] bool minimized() const;
    void attachEditor();
    // The dispatcher has to hold a device's own functions while it goes.
    void release(std::shared_ptr<VulkanDevice> device);// DEVICE_SINK_OK: the device ends here
    [[nodiscard]] ScopedFatalHandler restartOnFatal(const std::string &relaunchName) const;

    Frontend::Window *window;
    Scene *scene;
    Camera *camera;
    Frontend::GUI *gui;
    RenderSettings &settings;
    RendererFeedback &feedback;
    Restart restart;
    std::unique_ptr<VulkanRenderer> current;
    std::shared_ptr<VulkanDevice> next;
    // Theirs while no renderer stands, also past one that could not be built.
    HeldViews views;
    std::string restartEntry;
    int framesSinceLoss = kFramesBetweenLosses;
    bool deviceLost = false;
};
}// namespace Kataglyphis
