// applyRendererFeedback is the only writer of the editor's requests besides the editor; the renderer gets them const.

#include <gtest/gtest.h>

#include <type_traits>

#include "common/SavedViews.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/Particles.hpp"
#include "scene/SceneEdits.hpp"

import kataglyphis.vulkan.render_settings;

namespace {

using Kataglyphis::applyRendererFeedback;
using Kataglyphis::drawnSettings;
using Kataglyphis::RendererFeedback;
using Kataglyphis::RenderSettings;

// The renderer keeps a copy of the last frame's settings, so they must stay cheap and safe to copy.
static_assert(std::is_trivially_copyable_v<decltype(RenderSettings::scene)>
                && std::is_trivially_copyable_v<decltype(RenderSettings::renderer)>
                && std::is_trivially_copyable_v<decltype(RenderSettings::particles)>,
  "the renderer copies RenderSettings every frame");
// The edits alone own memory, which copies share; a member that allocates on a copy could throw there.
static_assert(std::is_nothrow_copy_constructible_v<RenderSettings> && std::is_nothrow_copy_assignable_v<RenderSettings>,
  "the renderer copies RenderSettings every frame");

RenderSettings settingsWithEveryRequestRaised()
{
    RenderSettings settings;
    settings.scene.shadow_resolution_changed = true;
    settings.scene.model_transform_changed = true;
    settings.scene.model_reload_requested = true;
    settings.scene.frame_scene_requested = true;
    settings.scene.view_request = { .action = Kataglyphis::ViewAction::Show, .row = 2 };
    settings.renderer.shader_hot_reload_triggered = true;
    settings.renderer.pathTracingRestartRequested = true;
    settings.renderer.screenshot_requested = true;
    settings.renderer.hdr_save_requested = true;
    settings.scene.selected_model_index = 3;
    settings.scene.model_position[0] = 1.0F;
    settings.scene.model_position[2] = -2.0F;
    settings.scene.model_rotation[1] = 45.0F;
    settings.scene.shadow_map_res_index = 1;
    settings.scene.num_shadow_cascades = 2;
    settings.scene.animation =
      Kataglyphis::AnimationClock{ .clip = 2, .playing = false, .speed = 0.5F, .timeS = 1.25F };
    return settings;
}

}// namespace

// The passes that would light, veil or smooth a view's values are off; what it shows or keeps for later stays.
TEST(RenderSettingsUnit, ADebugViewDrawsARasterFrameWithoutTheEffects)
{
    using Kataglyphis::VulkanRendererInternals::DebugView;
    using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
    using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
    RenderSettings asked = settingsWithEveryRequestRaised();
    asked.scene.clouds_enabled = true;
    asked.scene.cloud_shadows = true;
    asked.scene.fog_enabled = true;
    asked.scene.shadows_enabled = true;
    asked.scene.punctual_shadows_enabled = true;
    asked.scene.contact_shadow_length = 0.5F;
    asked.renderer.pathTracing = true;
    asked.renderer.raytracing = true;
    asked.renderer.rasterizationMode = RasterizationMode::Deferred;
    asked.renderer.auto_exposure = true;
    asked.renderer.exposure_ev = 1.5F;
    asked.renderer.temporal_aa = true;
    asked.renderer.traced_shadows = true;
    asked.renderer.traced_ao = true;
    asked.renderer.bent_normals = true;
    asked.renderer.reflections = true;

    const RenderSettings lit = drawnSettings(asked);
    EXPECT_TRUE(lit.renderer.pathTracing && lit.renderer.auto_exposure && lit.scene.fog_enabled)
      << "without a view a frame draws what it was asked to";

    asked.renderer.debug_view = DebugView::Roughness;
    const RenderSettings drawn = drawnSettings(asked);
    EXPECT_EQ(drawn.renderer.debug_view, DebugView::Roughness);
    EXPECT_FALSE(drawn.renderer.raytracing);
    EXPECT_FALSE(drawn.renderer.pathTracing);
    EXPECT_FALSE(drawn.scene.clouds_enabled);
    EXPECT_FALSE(drawn.scene.cloud_shadows);
    EXPECT_FALSE(drawn.scene.fog_enabled);
    EXPECT_FALSE(drawn.scene.punctual_shadows_enabled);
    EXPECT_FLOAT_EQ(drawn.scene.contact_shadow_length, 0.0F);
    EXPECT_FLOAT_EQ(drawn.renderer.ssao_strength, 0.0F);
    EXPECT_FALSE(drawn.renderer.traced_shadows || drawn.renderer.traced_ao) << "rays nobody sees";
    EXPECT_FALSE(drawn.renderer.bent_normals || drawn.renderer.reflections) << "a view shows no light to bend";
    EXPECT_FLOAT_EQ(drawn.renderer.bloom_strength, 0.0F);
    EXPECT_FALSE(drawn.renderer.auto_exposure);
    EXPECT_FALSE(drawn.renderer.temporal_aa);
    EXPECT_EQ(drawn.renderer.fxaaMode, FxaaMode::Off);
    EXPECT_FALSE(drawn.renderer.dither);

    EXPECT_TRUE(drawn.scene.shadows_enabled) << "the cascade view shows where the maps lie";
    EXPECT_EQ(drawn.renderer.rasterizationMode, RasterizationMode::Deferred);
    EXPECT_FLOAT_EQ(drawn.renderer.exposure_ev, 1.5F);
    EXPECT_TRUE(drawn.renderer.screenshot_requested && drawn.scene.model_reload_requested) << "a request was lost";
}

// The renderer acts on a request in the update it sees it, so a request left raised would act again next frame.
TEST(RenderSettingsUnit, ApplyingFeedbackSpendsEveryOneShotRequest)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    applyRendererFeedback(settings, RendererFeedback{});

    EXPECT_FALSE(settings.scene.shadow_resolution_changed);
    EXPECT_FALSE(settings.scene.model_transform_changed);
    EXPECT_FALSE(settings.scene.model_reload_requested);
    EXPECT_FALSE(settings.scene.frame_scene_requested) << "one press would hold the camera at the start view";
    EXPECT_EQ(settings.scene.view_request.action, Kataglyphis::ViewAction::None) << "one press would save every frame";
    EXPECT_FALSE(settings.renderer.shader_hot_reload_triggered);
    EXPECT_FALSE(settings.renderer.pathTracingRestartRequested);
    EXPECT_FALSE(settings.renderer.screenshot_requested) << "one F12 would save a screenshot every frame";
    EXPECT_FALSE(settings.renderer.hdr_save_requested) << "one click would save a file every frame";
}

// Without a load, the editor's selection and transform are the user's and must survive.
TEST(RenderSettingsUnit, FeedbackWithoutALoadKeepsTheSelectionAndTheTransform)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    applyRendererFeedback(settings, RendererFeedback{});

    EXPECT_EQ(settings.scene.selected_model_index, 3);
    EXPECT_FLOAT_EQ(settings.scene.model_position[0], 1.0F);
    EXPECT_FLOAT_EQ(settings.scene.model_position[2], -2.0F);
    EXPECT_FLOAT_EQ(settings.scene.model_rotation[1], 45.0F);
    EXPECT_EQ(settings.scene.shadow_map_res_index, 1);
    EXPECT_EQ(settings.scene.num_shadow_cascades, 2);
    EXPECT_EQ(settings.scene.animation.clip, 2U) << "a frame without a load must not restart the clip";
    EXPECT_FLOAT_EQ(settings.scene.animation.timeS, 1.25F);
}

// Another file's clips are not the ones the clock counted, so every load starts at its first clip's start, playing.
TEST(RenderSettingsUnit, APublishedLoadRestartsTheAnimationClock)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    RendererFeedback feedback;
    feedback.publishedModelIndex = 5;
    applyRendererFeedback(settings, feedback);

    EXPECT_EQ(settings.scene.animation.clip, 0U);
    EXPECT_TRUE(settings.scene.animation.playing);
    EXPECT_FLOAT_EQ(settings.scene.animation.speed, 1.0F);
    EXPECT_FLOAT_EQ(settings.scene.animation.timeS, 0.0F);
}

// The scene that is gone had them, and the next one has none until the editor adds some.
TEST(RenderSettingsUnit, APublishedLoadTakesTheEmittersAway)
{
    using Kataglyphis::VulkanRendererInternals::ParticleEmitter;
    RenderSettings settings;
    EXPECT_EQ(settings.particles.count, 0U) << "the program starts with particles";
    ASSERT_TRUE(addEmitter(settings.particles, ParticleEmitter{}));
    settings.particles.playing = false;
    applyRendererFeedback(settings, RendererFeedback{});
    EXPECT_EQ(settings.particles.count, 1U);
    RendererFeedback feedback;
    feedback.publishedModelIndex = 5;
    applyRendererFeedback(settings, feedback);
    EXPECT_EQ(settings.particles.count, 0U);
    EXPECT_TRUE(settings.particles.playing);
}

// They name the last scene's materials and lights by number, and the Sun shines in a new one.
TEST(RenderSettingsUnit, APublishedLoadTakesTheScenesEditsAway)
{
    RenderSettings settings;
    settings.edits.switchSun(false);
    applyRendererFeedback(settings, RendererFeedback{});
    EXPECT_FALSE(settings.edits.isSunOn()) << "a frame without a load must not undo an edit";
    RendererFeedback feedback;
    feedback.publishedModelIndex = 5;
    applyRendererFeedback(settings, feedback);
    EXPECT_TRUE(settings.edits == Kataglyphis::SceneEdits());
}

// A load places the model at the identity, so the inspector must restart there on the row the load names.
TEST(RenderSettingsUnit, APublishedLoadMovesTheSelectionAndResetsTheTransform)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    RendererFeedback feedback;
    feedback.publishedModelIndex = 5;
    applyRendererFeedback(settings, feedback);

    EXPECT_EQ(settings.scene.selected_model_index, 5);
    for (const float axis : settings.scene.model_position) { EXPECT_FLOAT_EQ(axis, 0.0F); }
    for (const float axis : settings.scene.model_rotation) { EXPECT_FLOAT_EQ(axis, 0.0F); }
    EXPECT_FALSE(settings.scene.model_transform_changed);
    EXPECT_EQ(settings.scene.shadow_map_res_index, 1) << "a load must not touch unrelated settings";
}

// A model the library does not list (an absolute KATAGLYPHIS_MODEL_OVERRIDE) selects no row.
TEST(RenderSettingsUnit, AnUnlistedLoadSelectsNoRow)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    RendererFeedback feedback;
    feedback.publishedModelIndex = -1;
    applyRendererFeedback(settings, feedback);

    EXPECT_EQ(settings.scene.selected_model_index, -1);
}

// A glTF's first directional light becomes the editor's Sun: its direction and colour, never its lux.
TEST(RenderSettingsUnit, APublishedSunSetsTheSunsDirectionAndColourButNotItsRadiance)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    settings.scene.directional_light_radiance = 7.5F;
    RendererFeedback feedback;
    feedback.publishedModelIndex = 2;
    feedback.publishedSun = Kataglyphis::VulkanRendererInternals::FrontendShared::PublishedSun{ { 0.48F, -0.8F, 0.36F },
        { 1.0F, 0.7F, 0.4F } };
    applyRendererFeedback(settings, feedback);

    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[0], 0.48F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[1], -0.8F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[2], 0.36F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_color[0], 1.0F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_color[1], 0.7F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_color[2], 0.4F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_radiance, 7.5F) << "the radiance is the editor's alone";
}

// A load without a Sun, and every frame without a load, leave the editor's Sun as the user set it.
TEST(RenderSettingsUnit, FeedbackWithoutASunKeepsTheEditorsSun)
{
    RenderSettings settings = settingsWithEveryRequestRaised();
    settings.scene.directional_light_direction[0] = 0.25F;
    settings.scene.directional_light_color[2] = 0.5F;
    RendererFeedback feedback;
    feedback.publishedModelIndex = 4;
    applyRendererFeedback(settings, feedback);
    applyRendererFeedback(settings, RendererFeedback{});

    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[0], 0.25F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_color[2], 0.5F);
}

// A load the framing moved the camera for hands its shadow distance to the editor, held to the slider's range.
TEST(RenderSettingsUnit, APublishedShadowDistanceBecomesTheEditorsWithinTheSliderRange)
{
    RenderSettings settings;
    settings.scene.shadow_distance = 42.0F;
    applyRendererFeedback(settings, RendererFeedback{});
    EXPECT_FLOAT_EQ(settings.scene.shadow_distance, 42.0F) << "a frame without a framing keeps the editor's";

    RendererFeedback feedback;
    feedback.publishedShadowDistance = 260.0F;
    applyRendererFeedback(settings, feedback);
    EXPECT_FLOAT_EQ(settings.scene.shadow_distance, 260.0F);
    feedback.publishedShadowDistance = 9000.0F;
    applyRendererFeedback(settings, feedback);
    EXPECT_FLOAT_EQ(settings.scene.shadow_distance, kMaxShadowDistance);
}

// The renderer sets the lens from the Camera tab every frame, so a framing's field of view must land there.
TEST(RenderSettingsUnit, APublishedFovBecomesTheCameraTabsWithinTheSliderRange)
{
    RenderSettings settings;
    settings.scene.camera_fov = 60.0F;
    applyRendererFeedback(settings, RendererFeedback{});
    EXPECT_FLOAT_EQ(settings.scene.camera_fov, 60.0F) << "a frame without a framing keeps the editor's";

    RendererFeedback feedback;
    feedback.publishedFov = 22.9F;
    applyRendererFeedback(settings, feedback);
    EXPECT_FLOAT_EQ(settings.scene.camera_fov, 22.9F);
    feedback.publishedFov = 5.0F;
    applyRendererFeedback(settings, feedback);
    EXPECT_FLOAT_EQ(settings.scene.camera_fov, kMinCameraFov);
}

// A clamp to the slider's ends would move the view, and end a flight, whose camera must stay where it put it.
TEST(RenderSettingsUnit, AShownViewSetsTheLensPastTheSliderAndTheSunAndTheModeItNames)
{
    using Kataglyphis::ViewMode;
    RenderSettings settings;
    settings.renderer.pathTracing = true;
    settings.scene.directional_light_direction[0] = 0.5F;
    settings.scene.directional_light_color[1] = 0.25F;
    const float ambient = settings.scene.directional_light_ambient;
    RendererFeedback feedback;
    feedback.publishedView = Kataglyphis::SavedView{};
    feedback.publishedView->camera.fov = 7.25F;
    applyRendererFeedback(settings, feedback);
    EXPECT_EQ(settings.scene.camera_fov, 7.25F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[0], 0.5F) << "a view without a sun moved it";
    EXPECT_TRUE(settings.renderer.pathTracing) << "a view without a mode changed it";

    // The load that brings the view's scene in publishes its own start; the view goes over it.
    feedback.publishedFov = 60.0F;
    feedback.publishedView->towardSun = { 1.0F, 2.0F, -3.0F };
    feedback.publishedView->mode = ViewMode::Deferred;
    applyRendererFeedback(settings, feedback);
    EXPECT_EQ(settings.scene.camera_fov, 7.25F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[0], 1.0F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[1], 2.0F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_direction[2], -3.0F);
    EXPECT_FLOAT_EQ(settings.scene.directional_light_color[1], 0.25F) << "a view holds no colour";
    EXPECT_FLOAT_EQ(settings.scene.directional_light_ambient, ambient) << "the ambient light is no part of a view";
    EXPECT_EQ(Kataglyphis::viewModeOf(settings.renderer), ViewMode::Deferred);
}

// Rust's every_mode_of_a_view_is_the_renderers_and_back; a traced mode keeps the raster path for the frames before it.
TEST(RenderSettingsUnit, EveryModeOfAViewIsTheRenderersAndBack)
{
    using Kataglyphis::ViewMode;
    using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
    RenderSettings settings;
    for (const ViewMode mode : { ViewMode::PathTraced, ViewMode::Deferred, ViewMode::RayTraced, ViewMode::Forward }) {
        Kataglyphis::pickViewMode(settings.renderer, mode);
        EXPECT_EQ(Kataglyphis::viewModeOf(settings.renderer), mode);
        if (mode == ViewMode::RayTraced) {
            EXPECT_EQ(settings.renderer.rasterizationMode, RasterizationMode::Deferred);
            EXPECT_FALSE(settings.renderer.pathTracing);
        }
    }
}

// A framing fits the fly speed to the scene, and the renderer sets the camera's from the Camera tab every frame.
TEST(RenderSettingsUnit, APublishedFlySpeedBecomesTheCameraTabsWithinTheSliderRange)
{
    RenderSettings settings;
    settings.scene.camera_fly_speed = 25.0F;
    applyRendererFeedback(settings, RendererFeedback{});
    EXPECT_FLOAT_EQ(settings.scene.camera_fly_speed, 25.0F) << "a frame without a framing keeps the editor's";

    RendererFeedback feedback;
    feedback.publishedFlySpeed = 0.433F;
    applyRendererFeedback(settings, feedback);
    EXPECT_FLOAT_EQ(settings.scene.camera_fly_speed, 0.433F);
    feedback.publishedFlySpeed = 0.0F;
    applyRendererFeedback(settings, feedback);
    EXPECT_FLOAT_EQ(settings.scene.camera_fly_speed, kMinCameraFlySpeed);
}

// Owner 2026-11-19: VSync on by default, as the Rust renderer and the browser present; a feedback never turns it off.
TEST(RenderSettingsUnit, VsyncIsOnByDefaultAndSurvivesFeedback)
{
    RenderSettings settings;
    EXPECT_TRUE(settings.renderer.vsync);
    applyRendererFeedback(settings, RendererFeedback{});
    EXPECT_TRUE(settings.renderer.vsync);
}
