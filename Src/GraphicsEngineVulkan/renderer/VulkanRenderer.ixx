module;
#include "common/SavedViews.hpp"
#include "renderer/BreadcrumbTrail.hpp"
#include "renderer/ColorTableFile.hpp"
#include "renderer/CullUniforms.hpp"
#include "renderer/DebugLines.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/PathTracingHistory.hpp"
#include "renderer/TemporalScene.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/light/punctual_light/TileLightGrid.hpp"
#include "scene/sky_box/SkyCells.hpp"
#include "scene/sky_box/SkyUniforms.hpp"
#include "scene/sky_box/SkyVisibility.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.renderer;

import kataglyphis.vulkan.as_manager;
import kataglyphis.vulkan.compute_bvh;
import kataglyphis.vulkan.scene_emitters;
import kataglyphis.vulkan.buffer_manager;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frame_capture;
import kataglyphis.vulkan.frame_sync;
import kataglyphis.vulkan.gpu_breadcrumbs;
import kataglyphis.vulkan.gpu_timing;
import kataglyphis.vulkan.global_ubo;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.denoise_stage;
import kataglyphis.vulkan.traced_occlusion_stage;
import kataglyphis.vulkan.occlusion_culler;
import kataglyphis.vulkan.path_tracing;
import kataglyphis.vulkan.pose_pass;
import kataglyphis.vulkan.post_stage;
import kataglyphis.vulkan.exposure_stage;
import kataglyphis.vulkan.bloom_stage;
import kataglyphis.vulkan.particle_stage;
import kataglyphis.vulkan.reflection_stage;
import kataglyphis.vulkan.scene_behind_stage;
import kataglyphis.vulkan.ssao_stage;
import kataglyphis.vulkan.fog_stage;
import kataglyphis.vulkan.fxaa_stage;
import kataglyphis.vulkan.hdr_present_stage;
import kataglyphis.vulkan.temporal_stage;
import kataglyphis.vulkan.rasterizer;
import kataglyphis.vulkan.outline_pass;
import kataglyphis.vulkan.wireframe_pass;
import kataglyphis.vulkan.debug_line_pass;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.render_stage_registry;
import kataglyphis.vulkan.deferred_rasterizer;
import kataglyphis.vulkan.raytracing;
import kataglyphis.vulkan.raytracing_compute;
import kataglyphis.vulkan.cascaded_shadow_map;
import kataglyphis.vulkan.punctual_shadow_map;
import kataglyphis.vulkan.sky_box;
import kataglyphis.vulkan.ambient_maps;
import kataglyphis.vulkan.computed_sky;
import kataglyphis.vulkan.uploaded_table;
import kataglyphis.vulkan.clouds;
import kataglyphis.vulkan.scene_ubo;
import kataglyphis.vulkan.screenshot_writer;
import kataglyphis.vulkan.swapchain;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.upload_queue;
import kataglyphis.vulkan.window;

export namespace Kataglyphis {

// Images of one kind of extent-sized target, and the bytes vkGetImageMemoryRequirements gives them.
struct SceneTargetGroup
{
    uint32_t images = 0;
    vk::DeviceSize bytes = 0;
    // Each image's samples times its format's texel bytes, which the allocator's rounding does not touch.
    vk::DeviceSize pixelBytes = 0;
};

// What the extent-sized targets hold right now; instrumentation for the tests and the memory measurement.
struct SceneTargetFootprint
{
    // The scene extent, the render scale's share of the output's.
    vk::Extent2D extent{};
    vk::Extent2D outputExtent{};
    // The HDR target every mode draws into and post reads.
    SceneTargetGroup color;
    // The forward path's depth and SSAO prepass depth; multisampled also its samples' colour and depth, and the spread.
    SceneTargetGroup forward;
    // The G-buffer and its depth.
    SceneTargetGroup deferred;
    // At the output's extent, as post's target is.
    SceneTargetGroup fxaa;
    // The picture and the editor's layer before an HDR surface; none on an SDR one.
    SceneTargetGroup hdrOutput;
    // The picked part's silhouette and its samples, at the output's extent, while the editor shows one.
    SceneTargetGroup outline;
    // The traced depth while a traced mode draws, and the path tracer's history while that one does.
    SceneTargetGroup traced;
    // Bloom's half-resolution targets, and SSAO's while it runs.
    SceneTargetGroup post;
    SceneTargetGroup clouds;
    // Temporal anti-aliasing's last mean and the one before it.
    SceneTargetGroup temporal;
    // The picture behind the glass, its levels among the bytes alone, and the glass's depth, while a raster frame shows any.
    SceneTargetGroup glass;
    // The path tracer's denoiser keeps buffers, not images.
    vk::DeviceSize denoiserBytes = 0;
    // And so does the traced occlusion of a deferred frame.
    vk::DeviceSize tracedOcclusionBytes = 0;
    // The reflections' two pyramids.
    vk::DeviceSize reflectionBytes = 0;
    // Occlusion culling's pyramid, and its lists and copied geometry, which the scene sizes.
    vk::DeviceSize cullingBytes = 0;
    // The particles' buffers, none without an emitter.
    vk::DeviceSize particleBytes = 0;

    [[nodiscard]] vk::DeviceSize totalBytes() const
    {
        return color.bytes + forward.bytes + deferred.bytes + fxaa.bytes + traced.bytes + post.bytes + clouds.bytes
               + temporal.bytes + glass.bytes + hdrOutput.bytes + outline.bytes + denoiserBytes + tracedOcclusionBytes
               + reflectionBytes + cullingBytes + particleBytes;
    }
};

// What a renderer is built on, made before it, so a refusal is known while nothing hangs on it yet.
struct RendererTarget
{
    std::shared_ptr<VulkanDevice> device;
    VulkanSwapChain swapchain;
};

// The saved views of the scene on screen, the flight through them, and one that waits for its scene.
struct HeldViews
{
    ViewBook book;
    std::optional<SavedView> pending;
};

class VulkanRenderer
{
  public:
    // The settings and feedback are the app's; the renderer keeps neither reference.
    VulkanRenderer(Kataglyphis::Frontend::Window *window,
      Scene *scene,
      Camera *camera,
      const RenderSettings &settings,
      RendererFeedback &feedback);

    // Goes on with the scene, the settings and the feedback of the renderer before it, on another device; loads nothing.
    VulkanRenderer(Kataglyphis::Frontend::Window *window,
      Scene *scene,
      Camera *camera,
      const RenderSettings &settings,
      RendererFeedback &feedback,
      RendererTarget target);

    void drawFrame(const RenderSettings &settings, RendererFeedback &feedback);

    void updateUniforms(Scene *scene_data, Camera *camera_data, const RenderSettings &asked);

    /// Adds a model to the current scene without replacing what is already
    /// there, and refreshes the descriptor sets that reference scene
    /// resources. Returns the new model's index - the value the raster paths
    /// push as objectIndex - or std::nullopt if loading failed.
    ///
    /// Lives here rather than on Scene alone because the caller would
    /// otherwise need the renderer's device and command pool, and because
    /// forgetting the descriptor refresh leaves the new model sampling
    /// whatever the previous scene had bound.
    std::optional<uint32_t> addModel(const std::string &modelPath, const glm::mat4 &modelMatrix);

    /// True while the startup model is still parsing on its worker. Tests and
    /// tools that need the scene populated must render frames until this
    /// clears - the renderer draws the sky meanwhile rather than blocking.
    [[nodiscard]] bool isModelLoadPending() const { return scene != nullptr && scene->isModelLoadPending(); }

    // The status bar's notice from the next update on, until a load starts: Rust's Notice::Hint, the startup's notes.
    void setNotice(std::string text) { setNotice(std::move(text), NoticeKind::Hint); }
    void setNotice(std::string text, NoticeKind kind)
    {
        output.notice = std::move(text);
        output.noticeKind = kind;
    }
    // Rust's Notice::Error, the same line in red, for the header templates of app/, which cannot name the kind.
    void setErrorNotice(std::string text) { setNotice(std::move(text), NoticeKind::Error); }

    // Keeps each scene's saved views as `<folder>/<scene>.json` from now on; without a folder they end with the run.
    void keepViewsIn(const std::filesystem::path &folder);
    // Shows `view` in the next update, or once the scene in flight has landed; a load that fails drops it.
    void startAtView(SavedView view) { pendingView = std::move(view); }
    // Hands them to the renderer on the next device, which goes on with them; this one has none from then on.
    [[nodiscard]] HeldViews takeViews();
    void adoptViews(HeldViews views);

    // Acts on the settings' one-shot requests; the caller spends them with applyRendererFeedback afterwards.
    void updateStateDueToUserInput(const RenderSettings &settings, RendererFeedback &feedback);
    bool hasDeviceLost() const { return device_lost_detected; }
    // An error of this renderer asked the window to close, and nobody else had.
    [[nodiscard]] bool closedTheWindow() const { return closed_window; }
    // Grades the picture with this table from the next frame on; false, and the last one stays, when it cannot.
    bool setColorTable(const LoadedColorTable &table);
    // True once the scene's sky visibility is baked and lights the raster and ray-traced frames.
    bool hasSkyVisibility() const { return skyVisibilityBound; }
    // No skybox faces loaded, so the sky is OxidANT's procedural gradient baked into the cubemap.
    bool skyIsAnalytic() const { return skyBox.usesAnalyticSky(); }
    // True once any frame has hit a fatal (non-recoverable) error - a failed
    // wait/submit or an invalid sync handle - that forced the window closed.
    // Distinct from hasDeviceLost(): a failed submit can leave a live device
    // that App::run() still tears down normally, but the run itself must
    // still be reported as a failure.
    [[nodiscard]] bool hasFatalFrameError() const { return fatal_frame_error; }
    // Drops in a row, with no frame drawn between, that end the run; each drop recreates the swapchain.
    static constexpr uint32_t kMaxConsecutiveDroppedFrames = 60;
    // Test seam, called by no production code: later fence and idle waits report eErrorDeviceLost, as after a loss.
    void simulateDeviceLossForTesting() { device_loss_simulated = true; }
    // Test seam, called by no production code: fresh ambient maps whose bake bails, as after a failed skybox upload.
    void simulateFailedAmbientBakeForTesting();
    // Test seam, called by no production code: the TLAS is gone, as after a createTLAS that failed past its release.
    void simulateMissingTlasForTesting();
    // Test seam, called by no production code: every fragment shades every light, the reference tiling must equal.
    void forceUntiledPunctualLightsForTesting(bool untiled) { untiledPunctualLightsForTesting = untiled; }
    // Test seam, called by no production code: the grid lists no light, so a test sees the shader read it.
    void blankTileLightListsForTesting(bool blank) { tileListsBlankedForTesting = blank; }
    // Test instrumentation: the last raster frame's tile-light grid; zero tiles when it shaded every light.
    [[nodiscard]] TileLightStats tileLightStats() const { return tileLights.stats(); }
    // Observes the device without extending its life, so a test can see when its last owner lets go.
    [[nodiscard]] std::weak_ptr<VulkanDevice> deviceLifetime() const { return device; }
    bool supportsHardwareRaytracing() const;
    // Whether the ray-traced mode and the path tracer run here, through the hardware or a compute pass.
    [[nodiscard]] bool tracesRays() const;
    // What the editor's ImGui Vulkan backend is created against.
    [[nodiscard]] std::shared_ptr<VulkanDevice> sharedDevice() const { return device; }
    /// The queue every scene load uploads through, so a test counts its submits and waits.
    [[nodiscard]] UploadQueue &getUploadQueue() { return *uploadQueue; }
    [[nodiscard]] vk::Instance vulkanInstance() const { return instance->getVulkanInstance(); }
    // The editor's pipeline draws in this, whatever the swapchain shows.
    [[nodiscard]] vk::Format editorFormat() const { return vulkanSwapChain.getSdrFormat(); }
    [[nodiscard]] uint32_t swapChainImageCount() const { return vulkanSwapChain.getNumberSwapChainImages(); }
    [[nodiscard]] vk::PresentModeKHR presentMode() const { return vulkanSwapChain.getPresentMode(); }
    [[nodiscard]] std::vector<vk::PresentModeKHR> offeredPresentModes() const;
    // Test instrumentation: an addModel must build one BLAS and keep the others' handles.
    [[nodiscard]] std::uint64_t bottomLevelBuildCount() const { return asManager.getBlasBuildCount(); }
    [[nodiscard]] std::vector<vk::AccelerationStructureKHR> bottomLevelHandles() const
    { return asManager.getBlasHandles(); }
    // Test instrumentation: a transform change updates the TLAS in the frame's command buffer, without a device drain.
    [[nodiscard]] std::uint64_t topLevelBuildCount() const { return asManager.getTlasBuildCount(); }
    [[nodiscard]] std::uint64_t topLevelUpdateCount() const { return asManager.getTlasUpdateCount(); }
    /// What every scene change builds its acceleration structures through, so a test counts its submits and waits.
    [[nodiscard]] Kataglyphis::VulkanRendererInternals::ASManager &accelerationStructures() { return asManager; }
    [[nodiscard]] std::uint64_t deviceIdleWaitCount() const { return deviceIdleWaits; }
    // Test instrumentation: what a scene change replaced and the frames in flight may still read.
    [[nodiscard]] std::size_t retiredSceneResourceCount() const { return sceneRetireQueue.size(); }
    // Test instrumentation: a replace that changes the shadowed lights reallocates the cube array.
    [[nodiscard]] std::weak_ptr<const Kataglyphis::Texture> punctualShadowCubes() const
    { return punctualShadows.cubeArrayLifetime(); }
    // Test instrumentation: the last punctual shadow pass's casters drawn through the alpha-test pipeline, every light.
    [[nodiscard]] unsigned int punctualCastersAlphaTested() const { return punctualShadows.getCastersAlphaTested(); }

    // -- headless frame capture (test / tooling instrumentation)
    //
    // The capture is recorded *inside* the frame's own command buffer, right
    // after the post stage has transitioned the swapchain image to
    // ePresentSrcKHR and before the present. Copying the image after
    // vkQueuePresentKHR would mean touching an image owned by the presentation
    // engine, so instead the copy is armed one frame ahead:
    //
    //     renderer->requestFrameCapture();
    //     ... one normal frame (updateUniforms + drawFrame) ...
    //     auto pixels = renderer->takeCapturedFrame(width, height);
    //
    // takeCapturedFrame() waits on the fence of the frame that recorded the
    // copy, so it never calls waitIdle and never blocks the frame path.
    // Returns tightly packed RGBA8 (swizzled from BGRA when the swapchain uses
    // a B8G8R8A8 format), or an empty vector when nothing was captured.
    bool supportsFrameCapture() const;
    void requestFrameCapture();
    std::vector<uint8_t> takeCapturedFrame(uint32_t &outWidth, uint32_t &outHeight);
    // The same arm-then-take pair for the HDR target post reads: raw RGBA16F texels, 8 bytes each.
    void requestHdrCapture();
    std::vector<uint8_t> takeCapturedHdrFrame(uint32_t &outWidth, uint32_t &outHeight);
    // The same pair for the exposure state post read, [adapted EV, target EV]; empty when nothing was captured.
    void requestExposureCapture() { exposureStage.requestCapture(); }
    [[nodiscard]] std::optional<std::array<float, 2>> takeCapturedExposure() { return exposureStage.takeCapture(); }
    // The same pair for the half-resolution bloom post adds: raw RGBA16F texels, 8 bytes each.
    void requestBloomCapture() { bloomCapture.request(); }
    std::vector<uint8_t> takeCapturedBloomFrame(uint32_t &outWidth, uint32_t &outHeight);

    // F12's PNGs go to `screenshots` below the working directory, as Rust's viewer writes them, unless a test says.
    void setScreenshotDirectory(std::filesystem::path directory) { screenshotDirectory = std::move(directory); }
    // Test instrumentation: F12's shot, as RGBA8 or as an HDR surface's RGBA16F; empty on failure.
    std::vector<uint8_t> renderShotForTesting(bool hdr, uint32_t &outWidth, uint32_t &outHeight);
    // Asked for and not yet rendered; drawFrame renders it after its present.
    [[nodiscard]] bool isScreenshotPending() const { return screenshotQueued; }
    // Test instrumentation: a shot's copy recorded and not taken, which only a shot in progress holds.
    [[nodiscard]] bool isScreenshotCopyPending() const { return screenshotCapture.isPending(); }
    // Until every PNG is on disk, or failed as logged.
    void waitForScreenshots();

    // False when the device failed its idle wait: the run ends and nothing was rebuilt.
    bool recreateSwapChain();
    void reprovisionPerImageResources();

    // The extent every scene target is sized at and the scene passes draw at: the render scale's share of the output.
    [[nodiscard]] vk::Extent2D sceneExtent() const { return sceneTargetExtent; }
    // The extent of the HDR picture that post reads: the scene's, or the output's under temporal upscaling.
    [[nodiscard]] vk::Extent2D pictureExtent() const { return pictureTargetExtent; }
    // The swapchain's, which post, FXAA, the editor and the captures but the HDR one draw at; F12's while it renders.
    [[nodiscard]] vk::Extent2D outputExtent() const
    { return screenshotOutputExtent.value_or(vulkanSwapChain.getSwapChainExtent()); }
    [[nodiscard]] vk::Format outputFormat() const
    { return screenshotOutputExtent.has_value() ? screenshotOutputFormat : vulkanSwapChain.getSwapChainFormat(); }
    // Test instrumentation: the last forward pass resolved its depth samples, which it does only for a reader.
    [[nodiscard]] bool forwardDepthWasResolved() const { return rasterizer.resolvedDepth(); }
    // Test and measurement instrumentation: one set of scene targets, and only the drawn raster path's.
    [[nodiscard]] SceneTargetFootprint sceneTargetFootprint();
    // Asks the driver, so the feedback for the profiler's Memory tab holds one of these at most a second old.
    [[nodiscard]] Kataglyphis::VulkanRendererInternals::FrontendShared::GpuMemoryUse readMemoryUse();
    // Test instrumentation: the cascades the last updateUniforms fit, which the shadow pass and the scene UBO read.
    [[nodiscard]] const std::vector<CascadeData> &cascadeFit() const { return dirShadowMap.getCascadeData(); }
    // Test instrumentation: the draws occlusion culling lists on the GPU, and its depth pyramid.
    [[nodiscard]] const Kataglyphis::VulkanRendererInternals::OcclusionCuller &occlusionCulling() const
    { return occlusionCuller; }
    // Test instrumentation: the last shadow pass's casters drawn through the alpha-test pipeline.
    [[nodiscard]] unsigned int cascadeCastersAlphaTested() const { return dirShadowMap.getCastersAlphaTested(); }
    // Test instrumentation: the draws the last shadow pass recorded for its casters.
    [[nodiscard]] unsigned int cascadeDrawCalls() const { return dirShadowMap.getDrawCalls(); }

    // A pass added here records, resizes and hot-reloads with the built-in ones, without editing this class.
    RenderStageRegistry::AddResult addRenderStage(RenderStage stage) { return renderStages.add(std::move(stage)); }
    // Drains the GPU first, since the stage's closures may own resources a frame in flight still reads.
    bool removeRenderStage(std::string_view name);
    [[nodiscard]] const RenderStageRegistry &renderStageRegistry() const { return renderStages; }
    // Benchmark seam, called by no production code: records image 0's commands and never submits them.
    bool recordCommandsUnsubmittedForBenchmark();

    VulkanRenderer(const VulkanRenderer &) = delete;
    VulkanRenderer &operator=(const VulkanRenderer &) = delete;
    VulkanRenderer(VulkanRenderer &&) = delete;
    VulkanRenderer &operator=(VulkanRenderer &&) = delete;
    // Drains the GPU; the members then release in reverse declaration order.
    ~VulkanRenderer();

  private:
    void shaderHotReload();

    // -- decomposed updateStateDueToUserInput handlers
    void handleShaderHotReloadRequest(
      const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings);
    // Allocates the drawn raster path's targets and frees the other path's, as Rust's pool drops what a frame lacks;
    // false when the device failed the wait before it, which ends the run.
    [[nodiscard]] bool ensureRasterPathTargets();
    // The swap alone, without the drain and the rebind; true when it changed anything.
    [[nodiscard]] bool allocateRasterPathTargets();
    [[nodiscard]] bool rasterPathTargetsMatch() const;
    // What the forward pass takes of the MSAA setting on this device; 1 while another path or a traced mode draws.
    [[nodiscard]] vk::SampleCountFlagBits forwardSamples() const;
    // What this frame needs its colour samples for, and whether the temporal mean reads them: of a smaller scene.
    [[nodiscard]] VulkanRendererInternals::ColorSampleUses colorSampleUses() const;
    [[nodiscard]] bool temporalReadsSamples() const;
    // Each feature's targets while it draws; a switch off retires them behind the frames in flight.
    // False when the first layouts of new ones were not submitted, which ends the run; so for each step below.
    [[nodiscard]] bool ensureFeatureTargets();
    [[nodiscard]] bool tracedDepthNeeded() const;
    // The ray tracer keeps no mean, so only the path tracer pays for the history's four floats a pixel.
    [[nodiscard]] bool pathTracingHistoryNeeded() const;
    [[nodiscard]] bool ensureTracedTargets();
    // The scene's draws and the depth pyramid while occlusion culling runs; what a change replaces is retired.
    void ensureOcclusionCulling();
    [[nodiscard]] bool occlusionCullingRuns() const;
    // While the path tracer draws and is denoised; without room for them the raw mean shows.
    void ensureDenoiseTargets();
    // While a deferred frame finds the sun or the sky by rays.
    void ensureTracedOcclusionTargets();
    [[nodiscard]] bool ensureTemporalTargets();
    // The scene's edges, the first time the wireframe view shows it.
    void ensureWireframe();
    // Unlike them, once made the fog's volume stays: its size follows no window.
    void ensureFogVolume();
    // The scene's sky visibility: starts its bake, binds it once it is in and places it in this frame's SceneUBO.
    void updateSkyVisibility();
    bool bindSkyVisibility(const BakedSkyVisibility &baked);
    [[nodiscard]] bool ensureCloudTargets();
    // SSAO's two pictures and the forward path's prepass depth, which only a raster frame with SSAO draws.
    void ensureSsaoTargets();
    // The picture behind the glass, which only a raster frame that draws glass last has.
    void ensureSceneBehind();
    [[nodiscard]] bool glassIsDrawnLast() const;
    [[nodiscard]] bool ssaoDrawsFrame() const;
    // A raster frame whose SSAO also tells the way the hidden light came from.
    [[nodiscard]] bool bentNormalsDrawFrame() const;
    // The pyramids while a deferred frame's surfaces mirror the picture.
    void ensureReflectionTargets();
    // Up to which roughness they do this frame, 0 for none.
    [[nodiscard]] float reflectionsRoughness() const;
    // The forward pass draws over SSAO's prepass depth this frame, instead of its own depth buffer.
    [[nodiscard]] bool forwardDepthIsPrepass() const;
    void handleSurfaceChange(
      const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings);
    void handleShadowResolutionChange(const GUISceneSharedVars &sceneSettings);
    void handleScreenshotRequest(
      const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings);
    // F12's PNG, SDR on an HDR surface too.
    void renderScreenshot();
    // Rust's render_shot: Shot's size and frames, offscreen, full-frame camera, no editor. The texels; empty on failure.
    [[nodiscard]] std::vector<uint8_t> renderShot(vk::Format format, uint32_t &outWidth, uint32_t &outHeight);
    // Hands the frame's copy of the scene's light to the screenshot writer.
    void writeHdrSave();
    // Draws a frame of the shot into `target` and waits; the one to `keep` is copied out. False on a failure.
    [[nodiscard]] bool submitScreenshot(Texture &target, bool keep);
    // A model dropped on the window replaces the scene through the asynchronous load.
    void handleDroppedFiles();
    // A frame dropped before its submit takes its captures' copies with it.
    void abandonUnsubmittedCaptures();
    // Tears down and re-creates dirShadowMap against the resolution/cascade
    // count frameSettings holds and the swapchain's current image count.
    // Shared by handleShadowResolutionChange (GUI-driven resolution change)
    // and reprovisionPerImageResources (swapchain image count change) - both
    // need the exact same cleanUp()+init()+createGraphicsPipeline() sequence,
    // just triggered by a different condition.
    void reinitShadowMapForCurrentSettings();
    // Re-creates the punctual cubes against the swapchain's image count and the shared layout, keeping the slots.
    void reinitPunctualShadows();
    // Gives the packed lights their cube slots and the cubes their lights; a replaced cube array is retired.
    void applyPunctualShadowSlots(std::vector<glm::vec4> &packedLights);
    void handleModelTransformChange(const GUISceneSharedVars &sceneSettings);
    // Queues the moved models' light rows and TLAS instances for the next frame's command buffer; false when the
    // change needs the full scene refresh (what queueLightUpdate names, or no TLAS to update).
    [[nodiscard]] bool queueTransformUpdate();
    // The light rows alone; false when a change needs the full scene refresh: another light count, new shadow cubes.
    [[nodiscard]] bool queueLightUpdate();
    // Records what the two above queued, before any pass reads the lights or traces the TLAS.
    void recordTransformUpdate(vk::CommandBuffer commandBuffer);
    std::vector<glm::vec4> pendingLightRows;
    bool tlasUpdatePending{ false };
    // Brings the scene to `clock` and queues what the device needs of it; a scene that already stands there is free.
    void poseScene(const AnimationClock &clock);
    // Gives the scene the editor's values in place of its file's; the frame's command buffer takes them over.
    void takeEdits(const SceneEdits &edits);
    void recordMaterialEdits(vk::CommandBuffer commandBuffer);
    // Poses the vertices on the device, and for a traced frame the acceleration structures over them.
    void recordPoseStage(const RenderStageFrame &frame);
    // The vertices are at an older pose than the scene's boxes, until a frame that poses them is submitted.
    bool posePending{ false };
    // Raster frames posed the vertices since the last traced one, which left the posed meshes' BLAS behind.
    bool posedBlasStale{ false };
    // Every renderer drain goes through here, so a test can count them.
    vk::Result waitForDeviceIdle();
    std::uint64_t deviceIdleWaits{ 0 };
    // A drain whose failure ends the run through endRunOnVulkanError; false then, and the caller rebuilds nothing.
    [[nodiscard]] bool waitForDeviceIdleOrEndRun(const char *message);

    // Which frames are submitted and which complete, so a scene change frees what it replaced without a drain.
    FrameSerials frameSerials;
    FrameRetireQueue sceneRetireQueue;
    // Released once every frame submitted so far has completed.
    void retireBehindFramesInFlight(std::function<void()> release);
    // Where a switch or a resize puts the targets it replaced: behind the frames in flight, or freed where none is.
    [[nodiscard]] RetireSink targetRetireSink();
    // Submits what `record` records ahead of the next frame, waiting only where none is in flight; false ended the run.
    [[nodiscard]] bool recordAheadOfNextFrame(const std::function<void(vk::CommandBuffer)> &record);
    // Polls the in-flight fences, then releases what no frame in flight still reads.
    void releaseRetiredSceneResources();
    void pollInFlightFences();
    // Per swapchain image: its sets still name a target a feature switch or a new render scale made or retired.
    std::vector<std::uint8_t> targetDescriptorsStale;
    void markTargetDescriptorsStale();
    // Per swapchain image: its sets still name what the last scene change replaced; rewritten before it records.
    std::vector<std::uint8_t> sceneDescriptorsStale;
    void markSceneDescriptorsStale();
    void refreshStaleSceneDescriptors(uint32_t image_index);
    void handleModelReloadRequest(const GUISceneSharedVars &sceneSettings);
    // Every replace starts here, which ends the notice, as a load does in Rust.
    void beginModelReplace(std::string modelPath);
    // Rust's Notice::Error for a load that did not install its model, kept until the next load starts.
    void reportModelLoadFailure(const ModelLoadFailure &failure);
    // A parsed model waits until the editor showed its upload stage, since the upload holds up the frame it runs in.
    [[nodiscard]] bool holdUploadForItsNotice(
      const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings);
    int uploadNoticeFrames{ 0 };
    // OxidANT's progress line for the load in flight, recomputed when the model it names or its stage changes.
    void publishLoadProgress();
    std::string loadProgressPath;
    bool loadProgressUploads{ false };
    // Frame the scene: the camera back at the loaded scene's start view, its field of view and fly speed published.
    void handleFrameSceneRequest(const GUISceneSharedVars &sceneSettings);
    // The Camera tab's VIEWS: OxidANT's book of the loaded scene's saved views, and the flight through them.
    ViewBook viewBook;
    std::optional<SavedView> pendingView;
    // Takes up the views of the scene on screen, filed under the name the editor shows.
    void openViews();
    // The camera, and the sun and the mode where the view names them; applyRendererFeedback gives the editor its share.
    void showView(const SavedView &view);
    void placeCamera(const ViewCamera &view);
    void handleViewRequest(const RenderSettings &settings);
    void advanceFlight(const RenderSettings &settings);
    // Republishes the views; a problem goes to the log and the status bar, as Rust's report does.
    void publishViews(const std::string &problem);
    // Reports what the scene now holds; applyRendererFeedback moves the editor's selection and inspector to it.
    void publishLoadedModel();

    // helper class for managing our buffers
    VulkanBufferManager vulkanBufferManager;

    // Shared with the device, which owns the surface, so both live while the scene or GUI holds the device.
    std::shared_ptr<VulkanInstance> instance;

    // Every Vulkan-owning member below releases before this reference, so it never outlives the device.
    std::shared_ptr<VulkanDevice> device;

    VulkanSwapChain vulkanSwapChain;

    Kataglyphis::Frontend::Window *window;
    Scene *scene;
    Camera *camera;
    // Whether the last load moved the camera, so a scene that keeps the fixed pose after it gets that pose back.

    // drawnSettings of the last per-frame call's, also for the paths that run outside one (addModel, resizes).
    RenderSettings frameSettings;
    std::uint32_t memoryReads{ 0 };
    std::optional<std::chrono::steady_clock::time_point> lastMemoryRead;
    // Written as the frame goes and copied out to the caller's feedback at the end of each per-frame call.
    RendererFeedback output;
    void drawFrameImpl();

    // -- pools
    // Into the swapchain image `image_index` names, or into `offscreen`, F12's shot, with image_index's sets.
    bool record_commands(uint32_t image_index,
      const Kataglyphis::VulkanRendererInternals::OutputTarget *offscreen = nullptr);

    // The built-in passes, in RenderStageOrder; each hook below is one stage's record step.
    void registerBuiltInStages();
    // The frame shows a computed sky that no submitted frame baked.
    [[nodiscard]] bool skyBakeDue() const { return skyBakePending && skyMode == kSkyModeComputed; }
    // The computed sky's table with the light maps baked from it, and the path tracer's cells of the sky, each when due.
    void recordSkyBakeStage(const RenderStageFrame &frame);
    void recordShadowStage(const RenderStageFrame &frame);
    void recordPunctualShadowStage(const RenderStageFrame &frame);
    void recordMainStage(const RenderStageFrame &frame);
    void recordCloudShadowStage(const RenderStageFrame &frame);
    void recordFogStage(const RenderStageFrame &frame);
    void recordCloudsStage(const RenderStageFrame &frame);
    void recordCloudUpsampleStage(const RenderStageFrame &frame);
    void recordTemporalStage(const RenderStageFrame &frame);
    void recordParticleStage(const RenderStageFrame &frame);
    [[nodiscard]] bool particlesDrawFrame() const;
    /// What this frame culls by: what the camera sees, or saw as the debug lines held it; none while culling is off.
    [[nodiscard]] std::optional<FrustumPlanes> cameraFrustum() const;
    /// What this frame picks the levels of detail by; none while the switch is off.
    [[nodiscard]] std::optional<Kataglyphis::VulkanRendererInternals::LodView> levelView() const;
    void recordPostStage(const RenderStageFrame &frame);
    // The one rule post and the fxaa stage decide this frame's target by.
    [[nodiscard]] bool fxaaFiltersFrame(const RenderStageFrame &frame) const;
    // The one rule the temporal stage, the clouds' compositing and FXAA go by; the projection asks it of its own settings.
    [[nodiscard]] bool temporalResolvesFrame() const;
    // What this frame draws, for the temporal stage to tell a picture that stands still.
    [[nodiscard]] Kataglyphis::VulkanRendererInternals::TemporalScene temporalScene() const;
    // Counts what changes the picture in place: another model, a transform, a pose, a shadow map.
    std::uint64_t sceneChanges{ 0 };

    // The swapchain's extent at the settings' render scale, set in updateSceneExtent; every scene target takes it.
    vk::Extent2D sceneTargetExtent{};
    void updateSceneExtent();
    // Resizes every scene stage when the render scale gives another extent; false when that ended the run.
    [[nodiscard]] bool applyRenderScale();
    // Resizes every stage to outputExtent() and its render-scaled scene extent; each image's sets follow as it records.
    [[nodiscard]] bool resizeStagesToOutput();
    // The HDR target every mode draws into; one for all frames in flight.
    Texture sceneColor;
    void createSceneColor();
    // What post, bloom and the histogram read: the scene's target, or `upscaled` while a mean of the output's extent
    // fills up a smaller scene's pixels over the frames.
    Texture upscaled;
    vk::Extent2D pictureTargetExtent{};
    [[nodiscard]] Texture &picture() { return upscaled.getImage() ? upscaled : sceneColor; }
    [[nodiscard]] vk::Extent2D wantedPictureExtent() const;
    void createPictureTarget(vk::CommandBuffer commands);
    // Resizes what is made of the picture when temporal AA turns on or off; false when that ended the run.
    [[nodiscard]] bool ensurePictureTarget();

    // Records the active raster path (forward Rasterizer or deferred
    // DeferredRasterizer) for this frame and publishes its visibility stats.
    // Extracted verbatim from record_commands; the frustum is passed in so its
    // deliberate post-shadow-pass ordering stays visible at the call site.
    void recordRasterPass(vk::CommandBuffer &commandBuffer,
      uint32_t image_index,
      std::span<const vk::DescriptorSet> rasterizer_descriptor_sets,
      const std::optional<FrustumPlanes> &camera_frustum);

    // The single predicate deciding whether recordRaytracingOrPathTracing will
    // actually dispatch this frame. Called from both record_commands (to skip
    // the raster and shadow passes) and recordRaytracingOrPathTracing (to gate
    // the RT/PT dispatch), so the two can never disagree. The TLAS-null term is
    // load-bearing: during the async model-load window RT/PT is requested but
    // cannot dispatch yet, so the raster pass must still run.
    [[nodiscard]] bool raytracingOwnsFrame(uint32_t image_index);
    // raytracingOwnsFrame's mode, per drawnRenderMode(): 0 raster, 1 RT, 2 PT.
    [[nodiscard]] int drawnRenderMode() const { return drawnRenderMode(frameSettings.renderer); }
    [[nodiscard]] bool showsDebugView() const
    { return frameSettings.renderer.debug_view != Kataglyphis::VulkanRendererInternals::DebugView::Off; }
    [[nodiscard]] int drawnRenderMode(
      const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings) const;

    // Records the ray-tracing or path-tracing pass (whichever the GUI selected)
    // when hardware RT is available and the TLAS is built, including the
    // path-tracing accumulation-reset bookkeeping. Extracted verbatim from
    // record_commands.
    void recordRaytracingOrPathTracing(vk::CommandBuffer &commandBuffer, uint32_t image_index, bool clouds_enabled);
    // Over the finished trace, so the path tracer's mean never holds a line.
    void recordTracedDebugLines(vk::CommandBuffer commandBuffer, uint32_t image_index);
    void create_command_pool();
    // Destroyed after every member below it, all of which allocate or record from it.
    vk::UniqueCommandPool graphics_command_pool;
    // Owns its two pools; the scene's loads hold it weakly, and its models' release waits on it.
    std::shared_ptr<UploadQueue> uploadQueue;

    // uniform buffers
    VulkanRendererInternals::GlobalUBO globalUBO{};
    std::vector<VulkanBuffer> globalUBOBuffer;
    std::vector<void *> globalUBOMapped;
    VulkanRendererInternals::SceneUBO sceneUBO{};
    std::vector<VulkanBuffer> sceneUBOBuffer;
    std::vector<void *> sceneUBOMapped;
    void create_uniform_buffers();
    // Returns false (and leaves the UBOs untouched) if image_index is out of
    // range for the currently sized UBO vectors.
    bool update_uniform_buffers(uint32_t image_index);
    void cleanUpUBOs();

    // Bins the punctual lights over this frame's scene extent and projection, after any recreate or rescale.
    TileLightGrid tileLights;
    // The rows the frames from now on read, count row first; the binner reads them on the CPU.
    std::vector<glm::vec4> cpuLightRows;
    // One swapchain image's tile grid and index list, host-visible and written beside its UBOs after its fence.
    struct TileLightBuffers
    {
        VulkanBuffer grid;
        VulkanBuffer indices;
        vk::DeviceSize gridBytes{ 0 };
        vk::DeviceSize indexBytes{ 0 };
    };
    std::vector<TileLightBuffers> tileLightBuffers;
    bool untiledPunctualLightsForTesting{ false };
    bool tileListsBlankedForTesting{ false };
    // Placeholders, so bindings 12 and 13 name a buffer before the first raster frame with lights.
    void createTileLightBuffers(uint32_t image_index);
    // Sets sceneUBO.lightTiles and fills this image's grid; zero tiles shade every light.
    void updateTileLights(uint32_t image_index);
    void writeTileLightDescriptorsForImage(uint32_t image_index);

    std::vector<vk::CommandBuffer> command_buffers;
    void create_command_buffers();

    // The ray-traced mode: the pipeline where the device has one, else the compute pass.
    Kataglyphis::VulkanRendererInternals::Raytracing raytracingStage;
    Kataglyphis::VulkanRendererInternals::RaytracingCompute raytracingComputeStage;
    Kataglyphis::VulkanRendererInternals::Rasterizer rasterizer;
    Kataglyphis::VulkanRendererInternals::DeferredRasterizer deferredRasterizer;
    Kataglyphis::VulkanRendererInternals::OcclusionCuller occlusionCuller;
    // Of the newest frame the GPU is done with; none until one was culled.
    std::optional<Kataglyphis::VulkanRendererInternals::CullCounts> occlusionCounts;
    Kataglyphis::VulkanRendererInternals::WireframePass wireframePass;
    Kataglyphis::VulkanRendererInternals::DebugLinePass debugLinePass;
    Kataglyphis::VulkanRendererInternals::HeldCullingView heldCullingView;
    // World to clip space of the view this frame culls with: the camera's, or the one the debug lines hold.
    glm::mat4 cullingViewProjection{ 1.0F };
    // Takes the culling view and lays the debug lines of the frame recorded next on this image.
    void updateDebugLines(uint32_t image_index);
    Kataglyphis::VulkanRendererInternals::ParticleStage particleStage;
    // Lays out the step of the frame recorded next on this image, and how the camera sees it.
    void prepareParticles(uint32_t image_index);
    Kataglyphis::VulkanRendererInternals::OutlinePass outlinePass;
    // Whether the editor shows a part with a line round it; without one its pictures go.
    [[nodiscard]] bool outlineDrawsFrame(const RenderStageFrame &frame) const;
    void recordOutlineStage(const RenderStageFrame &frame);
    Kataglyphis::VulkanRendererInternals::PathTracing pathTracing;
    Kataglyphis::VulkanRendererInternals::DenoiseStage denoiseStage;
    // Said once, until the size or the setting changes.
    bool denoiserTooLarge{ false };
    // Which shares of a deferred frame's light rays find, in place of the shadow maps and SSAO.
    struct TracedShares
    {
        bool sun{ false };
        bool sky{ false };
        [[nodiscard]] bool any() const { return sun || sky; }
    };
    Kataglyphis::VulkanRendererInternals::TracedOcclusionStage tracedOcclusionStage;
    Kataglyphis::VulkanRendererInternals::ReflectionStage reflectionStage;
    // What the settings ask and the drawn path, the device and the scene allow.
    [[nodiscard]] TracedShares tracedShares() const;
    // What the frame being recorded traces; its SceneUBO tells the lighting the same.
    TracedShares frameShares{};
    // Whether the frame's rays, of any mode, need the acceleration structures at the current pose.
    [[nodiscard]] bool tracesScene(bool tracingOwnsFrame) const;
    void recordTracedOcclusion(vk::CommandBuffer commandBuffer, uint32_t image_index);
    // globalUBO's, before temporal anti-aliasing moves it to the frame's sample.
    glm::mat4 steadyProjection{ 1.0F };
    // Said once, until the setting is off again.
    bool msaaRefused{ false };
    // Path-tracing temporal accumulation: ONE persistent full-float history
    // image (deliberately not per swapchain image - it must survive across
    // frames), the samples per pixel accumulated since the last reset, and the
    // key (camera view, light, quality) that history was accumulated against
    // - any change to it invalidates the history.
    Texture pathTracingAccumulation;
    uint64_t pathTracingAccumulatedSamples{ 0 };
    Kataglyphis::VulkanRendererInternals::PathTracingHistoryKey pathTracingLastHistory{};
    void createPathTracingAccumulationResources(vk::CommandBuffer commands);
    // RT/PT's primary-hit NDC depth, which the clouds read in place of a raster depth buffer.
    Texture tracedDepth;
    void createTracedDepthResources(vk::CommandBuffer commands);
    Kataglyphis::VulkanRendererInternals::PostStage postStage;
    Kataglyphis::VulkanRendererInternals::FxaaStage fxaaStage;
    // An HDR surface's last pass, and what the passes before it draw into there.
    Kataglyphis::VulkanRendererInternals::HdrPresentStage hdrPresentStage;
    [[nodiscard]] Kataglyphis::VulkanRendererInternals::OutputTarget tonemapTarget(const RenderStageFrame &frame) const;
    // OxidANT's temporal anti-aliasing: the frames' samples, their mean and its passes.
    Kataglyphis::VulkanRendererInternals::TemporalStage temporalStage;
    // The histogram and the exposure buffer post reads; declared before postDescriptors, which bind that buffer.
    Kataglyphis::VulkanRendererInternals::ExposureStage exposureStage;
    // OxidANT's poses into the vertex buffers of the meshes a clip moves.
    Kataglyphis::VulkanRendererInternals::PosePass posePass;
    // The settings' clock at the last reduce, whose difference is the adaptation's frame time.
    double lastExposureSeconds{ 0.0 };
    [[nodiscard]] Kataglyphis::VulkanRendererInternals::ExposureFrameParams exposureFrameParams();
    // bloom.slang's passes; declared before postDescriptors, which bind its output.
    Kataglyphis::VulkanRendererInternals::BloomStage bloomStage;
    // ssao.slang's passes over the raster paths' depth; declared before the shared sets, which bind its occlusion.
    Kataglyphis::VulkanRendererInternals::SsaoStage ssaoStage;
    Kataglyphis::VulkanRendererInternals::SceneBehindStage sceneBehindStage;
    // ssao.slang runs on a raster frame that shows SSAO or contact shadows.
    [[nodiscard]] bool ssaoRuns() const;
    // How far off a contact shadow's caster may stand this frame; 0 without them and without shadows.
    [[nodiscard]] float contactReach() const;

    // Declared before the sky pass, whose sets name its table.
    Kataglyphis::ComputedSky computedSky;
    // The cells the path tracer draws the frame's sky by, and the table it loads them from.
    Kataglyphis::SkyCells skyCells;
    Kataglyphis::UploadedTable skyCellsTable;
    // After the frame's sky, sun and ambient light are in sceneUBO.
    void followSkyCells(bool samplesSky);
    // Drawn inside the main stage, into the HDR target post reads.
    Kataglyphis::SkyBox skyBox;
    // Baked from skyBox's cube after its init and again on a shader reload, and from computedSky's table as it changes.
    Kataglyphis::AmbientMaps ambientMaps;
    // The sky the last uniforms were filled for, a SkyUniforms.hpp mode.
    float skyMode{ kSkyModeCubeMap };
    // The computed sky's table or maps are behind it, until a frame that shows it is submitted.
    bool skyBakePending{ false };
    // Set 0 names the computed sky's cubes instead of the skybox's.
    bool computedCubesBound{ false };
    Kataglyphis::Clouds clouds;
    // The share of the sun's light that reaches the fog, which the shared sets and the sky's bind.
    Kataglyphis::VulkanRendererInternals::FogStage fogStage;
    // The depth this frame's scene was drawn with, in its layout after the main stage.
    [[nodiscard]] Kataglyphis::Clouds::SceneDepth drawnSceneDepth();
    Kataglyphis::CascadedShadowMap dirShadowMap;
    // Set at the end of reinitShadowMapForCurrentSettings(): a re-init leaves
    // every swapchain image but the next one drawFrame() acquires holding
    // stale (or default-constructed) light matrices, because dirShadowMap's
    // own seed loop runs before updateUniforms() has recomputed cascadeData
    // for the new settings. Consumed (and cleared) by update_uniform_buffers(),
    // the first point in the frame where cascadeData is guaranteed fresh.
    bool lightMatricesNeedFullReseed{ false };
    // Cube shadow maps for the first point and spot lights; the slots survive a re-init.
    Kataglyphis::PunctualShadowMaps punctualShadows;
    std::vector<Kataglyphis::PunctualShadowSlot> punctualShadowSlots;

    // -- synchronization
    // All frame-sync primitives (current_frame, frame_sync_count, the per-frame
    // image_available/in_flight_fences and the per-swapchain-image
    // render_finished_by_image/images_in_flight_fences) live in FrameSync; see
    // kataglyphis.vulkan.frame_sync for why the sizing split is load-bearing.
    FrameSync frameSync;
    bool createSynchronization();

    // -- per-pass GPU timing (timestamp query pool); see
    // kataglyphis.vulkan.gpu_timing for the layout invariants (the per-image
    // slice sizing and the "never read an unrecorded slice" guard are
    // load-bearing).
    GpuTimingSubsystem gpuTiming;
    // A marker at every label scope of a frame, read back after a device loss; sized per swapchain image too.
    GpuBreadcrumbs breadcrumbs;
    // Ends the run on a failed Vulkan call; a device loss also logs its breadcrumbs, once.
    void endRunOnVulkanError(const char *message, vk::Result errorCode);
    // Logs the breadcrumbs and the fault info once per device, on whichever path first saw the loss.
    void reportDeviceLossOnce();
    bool device_loss_reported{ false };

    // -- headless frame capture (see requestFrameCapture above); see
    // kataglyphis.vulkan.frame_capture for the arm/record/bind/take lifecycle.
    FrameCapture frameCapture;
    FrameCapture hdrCapture;
    // "Save as .hdr"; its own, so a test's capture and a save never share a copy.
    FrameCapture hdrSave;
    FrameCapture bloomCapture;
    FrameCapture screenshotCapture;
    ScreenshotWriter screenshotWriter;
    std::filesystem::path screenshotDirectory{ "screenshots" };
    bool screenshotQueued{ false };
    // Set while the shot renders, so every stage sizes and the projection frames at its extent.
    std::optional<vk::Extent2D> screenshotOutputExtent;
    vk::Format screenshotOutputFormat{ vk::Format::eUndefined };
    // Set while the shot hands the screen's path-tracing history back, so the resize keeps it and its mean goes on.
    bool keepPathTracingHistory{ false };

    // Released before the device, after the destructor drained the GPU, so a stage's captured resources go first.
    RenderStageRegistry renderStages;

    Kataglyphis::VulkanRendererInternals::ASManager asManager;
    // Its stand-in on a device without ray tracing.
    Kataglyphis::VulkanRendererInternals::ComputeBvh computeBvh;
    // The glowing meshes the path tracer draws light from, whichever way its rays go.
    Kataglyphis::VulkanRendererInternals::SceneEmitters sceneEmitters;
    // Each mesh's first instance in what this frame's rays walk, by its place among the scene's; empty without one.
    [[nodiscard]] std::vector<uint32_t> firstInstancesOfMeshes() const;
    // Brings the image's tables to this frame and binds them; false when they could not be written.
    [[nodiscard]] bool bindSceneEmitters(uint32_t image_index);
    // Whether a ray can hit something, which a traced frame needs: a TLAS, or a model with a BVH.
    [[nodiscard]] bool sceneTraceable() const;
    // Builds the image's top level for the compute passes and binds it; false when it could not be built.
    [[nodiscard]] bool bindTraceTopLevel(uint32_t image_index);
    VulkanBuffer objectDescriptionBuffer;
    // The scene's packed punctual lights; rebuilt with the object descriptions on every scene change.
    VulkanBuffer punctualLightBuffer;
    // The last fill of the two buffers above. Releasing either waits for it, since a fill may still write it.
    UploadTicket objectDescriptionTicket;
    std::size_t punctualLightRowCount{ 0 };
    void create_object_description_buffer();
    // Discards and re-uploads the object-description buffer. The scene-changed
    // paths (finishModelLoad / addModel / updateStateDueToUserInput) all do this
    // identical pair before rebuilding acceleration structures and descriptors;
    // the surrounding AS/descriptor steps differ per path and stay inline.
    void rebuildObjectDescriptions();
    void updateObjectDescriptionDescriptorSets();
    void writeObjectDescriptionDescriptorsForImage(uint32_t image_index);

    // -- descriptor set groups (each owns one layout + pool + per-swapchain-
    // image sets; see kataglyphis.vulkan.descriptor_set_group)
    DescriptorSetGroup sharedRenderDescriptors;
    void createSharedRenderDescriptorResources();
    // Only where a draw brings its own textures (MaterialTextureIndexing::DrawSet): the layouts its passes name.
    DescriptorSetGroup drawTextureLayout;
    DescriptorSetGroup emptySetLayout;
    void logDrawSetStageTextures() const;
    // The sets a pass's pipeline layout names: the shared one, and those the pass or its draws bring.
    [[nodiscard]] std::vector<vk::DescriptorSetLayout> materialPassLayouts() const;
    [[nodiscard]] std::vector<vk::DescriptorSetLayout> deferredGeometryLayouts() const;
    [[nodiscard]] std::vector<vk::DescriptorSetLayout> deferredLightingLayouts() const;
    void updateTexturesInSharedRenderDescriptorSet();
    void writeTexturesForImage(uint32_t image_index);
    void updateUBODescriptorSets();

    // The colour table post reads, one texel while none is loaded, and its colours a side, 0 then.
    std::unique_ptr<Texture> colorTable;
    uint32_t colorTableSize{ 0 };
    bool makeColorTable(const LoadedColorTable &table);

    // How much sky each place in the scene sees, one texel until a bake is in, and the bake it is of.
    std::unique_ptr<Texture> skyVisibility;
    std::shared_ptr<SkyVisibilityBake> skyVisibilityBake;
    bool skyVisibilityBound{ false };

    DescriptorSetGroup postDescriptors;
    void create_post_descriptor_resources();
    void updatePostDescriptorSets();
    void writePostDescriptorsForImage(uint32_t image_index);
    // The occlusion the lit passes scale their ambient light by, or white while SSAO does not run.
    void writeOcclusionForImage(uint32_t image_index);
    void writeSceneBehindForImage(uint32_t image_index);
    // What post, the bloom and the temporal stage bind for the clouds: their target, or the HDR one while they are off.
    [[nodiscard]] std::pair<vk::ImageView, vk::ImageLayout> cloudBinding();

    DescriptorSetGroup gbufferDescriptors;
    void create_gbuffer_descriptor_resources();
    void updateGBufferDescriptorSets();
    void writeGBufferDescriptorsForImage(uint32_t image_index);

    DescriptorSetGroup raytracingDescriptors;
    void createRaytracingDescriptorResources();
    // Each change they depend on (TLAS, targets, image count) marks them stale or, after a drain, rewrites them all.
    void updateRaytracingDescriptorSets();
    void writeRaytracingDescriptorsForImage(uint32_t image_index);

    void finishModelLoad();

    // The single entry point every scene-changing path (finishModelLoad,
    // addModel, handleModelTransformChange, handleModelReloadRequest) must go
    // through: rebuilds the object-description buffer, rebuilds the
    // acceleration structure (the new models' BLAS plus the TLAS via
    // createASForScene when geometry changed, TLAS-only via createTLAS for a
    // transform-only change queueTransformUpdate cannot take), retires what
    // they replaced behind the frames in flight, and marks every image's
    // scene descriptors stale, rewritten before that image records next. A
    // caller that rebuilds the AS without also going through this helper is
    // exactly the bug this consolidates away - see BuildIntegrity's
    // AccelerationStructureRebuildsGoThroughTheSceneChangeHelper gate.
    void refreshAfterSceneChange(bool rebuildBottomLevel);

    void updateAllDescriptorSets();
    void cleanUpDescriptorResources();
    void initDescriptorResources();

    bool checkChangedFramebufferSize();
    bool device_lost_detected{ false };
    bool closed_window{ false };
    bool fatal_frame_error{ false };
    // Frames dropped since the last submit; kMaxConsecutiveDroppedFrames of them end the run.
    uint32_t consecutive_dropped_frames{ 0 };
    bool device_loss_simulated{ false };
};
}// namespace Kataglyphis
