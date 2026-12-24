module;

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.gui;

import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.window;

export namespace Kataglyphis::Frontend {
class GUI
{
  public:
    // The editor writes the app's settings and shows the renderer's feedback; both outlive it.
    GUI(Window *window, RenderSettings &settings, const RendererFeedback &feedback);

    // The first call also makes the editor; one after detachRenderer() goes on with it on another device.
    void initializeVulkanContext(const std::shared_ptr<VulkanDevice> &device,
      const vk::Instance &instance,
      vk::Format post_color_format,
      uint32_t image_count);

    void setUserSelectionForRRT(bool rrtCapabilitiesAvailable);

    // Hidden, the GUI still runs its frame but draws nothing and gives the scene the whole image (the goldens).
    void setOverlayVisible(bool visible) { overlayVisible = visible; }
    [[nodiscard]] bool isOverlayVisible() const { return overlayVisible; }

    void render();

    // What the renderer draws, per drawnRenderMode(): a ray- or path-tracing pick shows raster until a TLAS exists.
    [[nodiscard]] int displayedRenderMode() const;
    // The scene's model as the editor names it, listed or not; empty while the scene holds none.
    [[nodiscard]] std::string_view loadedModelName() const;
    // The Skybox's kind in its inspector title, as Rust's: the procedural sky until a cube map is loaded.
    [[nodiscard]] std::string_view skyboxSubtitle() const;
    // The Sky tab's line, Rust's, while the procedural sky stands in; null while a cube map draws.
    [[nodiscard]] const char *skyNote() const;
    // The POST panel's Adapted row: the auto exposure's EV a few frames late; empty with it off or unread.
    [[nodiscard]] std::string adaptedExposureLabel() const;
    // The status bar's notice line as the last frame drew it; empty while there is none or the editor is hidden.
    [[nodiscard]] std::string_view drawnNotice() const;
    // The colour that line took: muted for a load in flight, amber for a hint, red for a failed load; none undrawn.
    [[nodiscard]] std::optional<VulkanRendererInternals::FrontendShared::NoticeTone> drawnNoticeTone() const;
    // The Renderer tab's Use since the last call: the adapter's entry label, empty for none.
    [[nodiscard]] std::string takeAdapterRequest();

    // Frees what the editor holds on the device and keeps the editor: its layout, its fonts and what is typed.
    void detachRenderer();
    void cleanUp();

    ~GUI();

  private:
    struct StudioState;

    void create_gui_context();
    void create_vulkan_backend(const vk::Instance &instance, vk::Format post_color_format, uint32_t image_count);

    [[nodiscard]] int renderMode() const;
    void setRenderMode(int mode);
    [[nodiscard]] bool tracingAvailable() const;
    // Both render-mode controls: one rule for what they show and what a press picks.
    void renderModeSwitch(const char *id, float width);

    void renderDocks(float uiScale);
    void renderMenuBar();
    void renderStatusBar();
    void renderSceneDock(float width);
    void renderModelLibrary();
    void renderInspectorDock(float width);
    void renderProfilerDock(float height);
    void renderLightInspector();
    void renderCameraInspector();
    void renderModelInspector();
    void renderAnimationRows();
    void renderSkyInspector();
    void renderRenderInspector();
    void renderQualityRows();
    void renderRenderScaleRows();
    void renderAdapterRows();
    void renderProfilerTab();
    void renderVisibilityTab();
    void renderViewportOverlay(float sceneX0, float sceneY0, float sceneX1, float sceneY1);
    void renderFloatingWindows();

    std::shared_ptr<VulkanDevice> device{ nullptr };
    Window *window{ nullptr };
    vk::DescriptorPool gui_descriptor_pool{};

    GUISceneSharedVars &guiSceneSharedVars;
    Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &guiRendererSharedVars;
    const RendererFeedback &rendererFeedback;

    bool renderUserSelectionForRRT = true;
    bool overlayVisible = true;
    std::unique_ptr<StudioState> studio;
};

}// namespace Kataglyphis::Frontend
