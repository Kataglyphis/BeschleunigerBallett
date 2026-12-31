module;

#include <algorithm>
#include <array>
#include <iterator>

#include "common/SavedViews.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/Particles.hpp"
#include "scene/SceneEdits.hpp"

export module kataglyphis.vulkan.render_settings;

export import kataglyphis.vulkan.gui_renderer_shared_vars;
export import kataglyphis.vulkan.gui_scene_shared_vars;

export namespace Kataglyphis {

using VulkanRendererInternals::FrontendShared::NoticeKind;
using VulkanRendererInternals::FrontendShared::RendererFeedback;

/// Owned by the app: the editor writes it, the renderer reads it by const reference every frame.
struct RenderSettings
{
    GUISceneSharedVars scene;
    VulkanRendererInternals::FrontendShared::GUIRendererSharedVars renderer;
    /// Seconds the app has run, which moves the clouds' wind; tests leave it at 0 to stay deterministic.
    double time_seconds = 0.0;
    /// The scene's emitters and their clock, which no preference keeps.
    VulkanRendererInternals::ParticleSettings particles;
    /// What the editor holds in place of the file's materials and lights, which no preference keeps.
    SceneEdits edits;
};

/// What a frame draws of `asked`: a debug view is a raster frame without the passes that would change its values.
/// The shadow maps' switch and the exposure stay, since the cascade view reads the one and no view the other.
inline RenderSettings drawnSettings(const RenderSettings &asked)
{
    RenderSettings drawn = asked;
    if (asked.renderer.debug_view == VulkanRendererInternals::DebugView::Off) { return drawn; }
    drawn.scene.clouds_enabled = false;
    drawn.scene.cloud_shadows = false;
    drawn.scene.fog_enabled = false;
    drawn.scene.punctual_shadows_enabled = false;
    drawn.scene.contact_shadow_length = 0.0F;
    drawn.renderer.raytracing = false;
    drawn.renderer.pathTracing = false;
    drawn.renderer.ssao_strength = 0.0F;
    drawn.renderer.traced_shadows = false;
    drawn.renderer.traced_ao = false;
    drawn.renderer.bent_normals = false;
    drawn.renderer.reflections = false;
    drawn.renderer.auto_exposure = false;
    drawn.renderer.bloom_strength = 0.0F;
    drawn.renderer.temporal_aa = false;
    drawn.renderer.fxaaMode = VulkanRendererInternals::FrontendShared::FxaaMode::Off;
    drawn.renderer.dither = false;
    return drawn;
}

/// The mode a view saves: the editor's pick, which draws raster until the traced scene is built.
inline ViewMode viewModeOf(const VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &renderer)
{
    if (renderer.pathTracing) { return ViewMode::PathTraced; }
    if (renderer.raytracing) { return ViewMode::RayTraced; }
    const bool deferred =
      renderer.rasterizationMode == VulkanRendererInternals::FrontendShared::RasterizationMode::Deferred;
    return deferred ? ViewMode::Deferred : ViewMode::Forward;
}

/// Rust's set_mode: a traced mode leaves the raster path alone, which draws until the traced scene is built.
inline void pickViewMode(VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &renderer, ViewMode mode)
{
    using VulkanRendererInternals::FrontendShared::RasterizationMode;
    renderer.raytracing = mode == ViewMode::RayTraced;
    renderer.pathTracing = mode == ViewMode::PathTraced;
    if (mode == ViewMode::Forward) { renderer.rasterizationMode = RasterizationMode::Forward; }
    if (mode == ViewMode::Deferred) { renderer.rasterizationMode = RasterizationMode::Deferred; }
}

/// Called after VulkanRenderer::updateStateDueToUserInput: the one-shot requests it acted on are spent, and a model
/// that landed resets the inspector to the identity the load placed it at and the clock to its first clip's start.
inline void applyRendererFeedback(RenderSettings &settings, const RendererFeedback &feedback)
{
    settings.scene.shadow_resolution_changed = false;
    settings.scene.model_transform_changed = false;
    settings.scene.model_reload_requested = false;
    settings.scene.frame_scene_requested = false;
    settings.scene.view_request = ViewRequest{};
    settings.renderer.shader_hot_reload_triggered = false;
    settings.renderer.pathTracingRestartRequested = false;
    settings.renderer.screenshot_requested = false;
    settings.renderer.hdr_save_requested = false;
    if (feedback.publishedModelIndex.has_value()) {
        settings.scene.selected_model_index = *feedback.publishedModelIndex;
        std::fill(std::begin(settings.scene.model_position), std::end(settings.scene.model_position), 0.0F);
        std::fill(std::begin(settings.scene.model_rotation), std::end(settings.scene.model_rotation), 0.0F);
        settings.scene.animation = AnimationClock{};
        // They stood where they made sense in the scene that is gone.
        settings.particles = VulkanRendererInternals::ParticleSettings{};
        settings.edits = SceneEdits{};
    }
    if (feedback.publishedShadowDistance.has_value()) {
        settings.scene.shadow_distance =
          std::clamp(*feedback.publishedShadowDistance, kMinShadowDistance, kMaxShadowDistance);
    }
    if (feedback.publishedFov.has_value()) {
        settings.scene.camera_fov = std::clamp(*feedback.publishedFov, kMinCameraFov, kMaxCameraFov);
    }
    if (feedback.publishedFlySpeed.has_value()) {
        settings.scene.camera_fly_speed = cameraFlySpeed(*feedback.publishedFlySpeed);
    }
    // The radiance stays the editor's: glTF gives lux, and the renderer has no exposure to turn them into radiance.
    if (feedback.publishedSun.has_value()) {
        std::copy(feedback.publishedSun->direction.begin(),
          feedback.publishedSun->direction.end(),
          std::begin(settings.scene.directional_light_direction));
        std::copy(feedback.publishedSun->color.begin(),
          feedback.publishedSun->color.end(),
          std::begin(settings.scene.directional_light_color));
    }
    // Last, as a view shown when its scene lands goes over what the load set.
    if (feedback.publishedView.has_value()) {
        // Unclamped: the slider's ends would move a view, and a flight ends where anything moved its camera.
        settings.scene.camera_fov = feedback.publishedView->camera.fov;
        if (const auto &sun = feedback.publishedView->towardSun; sun.has_value()) {
            std::copy(sun->begin(), sun->end(), std::begin(settings.scene.directional_light_direction));
        }
        if (const auto &mode = feedback.publishedView->mode; mode.has_value()) {
            pickViewMode(settings.renderer, *mode);
        }
    }
}

}// namespace Kataglyphis
