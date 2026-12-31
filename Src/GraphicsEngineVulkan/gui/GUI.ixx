module;

#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vulkan/vulkan.hpp>

#include "scene/ModelPicker.hpp"

export module kataglyphis.vulkan.gui;

import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.user_settings;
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

    /// The eye the next frame is drawn from, which the scene tools aim along, and what it orbits, where emitters go.
    void lookThrough(const glm::vec3 &position, const glm::vec3 &direction, const glm::vec3 &target);
    /// The part of the model the last click picked, which gets a box and handles.
    void showPicked(const std::optional<PickedPart> &part);

    void render();

    /// The docks and the UI's scale as the user has them, which their own defaults keep.
    [[nodiscard]] const EditorLayout &layout() const;
    void setLayout(const EditorLayout &wanted);
    /// What the View menu asked to do with those defaults in the last frame, once.
    [[nodiscard]] PreferencesRequest takePreferencesRequest();

    /// The ray of a click on the scene in the last frame, once.
    [[nodiscard]] std::optional<PickRay> takePick();
    /// A handle of the scene tools holds the pointer, so the camera has to let go of it.
    [[nodiscard]] bool holdsPointer() const;

    // What the renderer draws, per drawnRenderMode(): raster until a TLAS exists, and under a debug view.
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
    // The viewport chip's text as the last frame drew it: the load in flight, else the render mode; empty undrawn.
    [[nodiscard]] std::string_view drawnChip() const;
    // The Renderer tab's Use since the last call: the adapter's relaunch name, empty for none.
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

    // Undo and redo by their keys; the Edit menu takes the same steps.
    void takeSteps();

    void renderDocks(float uiScale);
    void renderMenuBar();
    void renderStatusBar();
    void renderSceneDock(float width);
    void renderModelLibrary();
    void renderInspectorDock(float width);
    void renderProfilerDock(float height);
    void renderLightInspector();
    void renderCameraInspector();
    void renderViewRows();
    void renderModelInspector();
    void renderMaterialRows();
    void renderLightRows();
    void renderAnimationRows();
    void renderParticleRows();
    void renderSkyInspector();
    void renderRenderInspector();
    void renderQualityRows();
    void renderRenderScaleRows();
    void renderDebugRows();
    void renderDebugLineRows();
    void renderAdapterRows();
    void renderProfilerTab();
    void renderVisibilityTab();
    void renderMemoryTab();
    void renderSceneTools(float sceneX0, float sceneY0, float sceneX1, float sceneY1);
    void renderViewportOverlay(float sceneX0, float sceneY0, float sceneX1, float sceneY1);
    void renderFloatingWindows();

    std::shared_ptr<VulkanDevice> device{ nullptr };
    Window *window{ nullptr };
    vk::DescriptorPool gui_descriptor_pool{};

    RenderSettings &renderSettings;
    // Its two parts, by the names the controls use.
    GUISceneSharedVars &guiSceneSharedVars;
    Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &guiRendererSharedVars;
    const RendererFeedback &rendererFeedback;

    bool renderUserSelectionForRRT = true;
    bool overlayVisible = true;
    std::unique_ptr<StudioState> studio;
};

}// namespace Kataglyphis::Frontend
