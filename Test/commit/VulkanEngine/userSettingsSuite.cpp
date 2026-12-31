// The user's own defaults and the editor's undo, in the schema both renderers share, checked against the bridge itself.

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"
#include "oxidant_bridge/settings.h"
#include "renderer/DebugView.hpp"

import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.user_settings;

namespace {

namespace ox = kataglyphis::oxidant::settings;
using Kataglyphis::EditorLayout;
using Kataglyphis::PreferencesAnswer;
using Kataglyphis::RenderSettings;
using Kataglyphis::SettingsHistory;
using Kataglyphis::UserPreferences;
using Kataglyphis::TestSupport::readFileText;
using Kataglyphis::TestSupport::ScopedTempDir;
using Kataglyphis::VulkanRendererInternals::DebugView;
using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MsaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::Tonemapper;

rust::Box<ox::PreferenceBook> bookIn(const std::filesystem::path &folder)
{
    const std::u8string utf8 = folder.u8string();
    const std::vector<std::uint8_t> bytes(utf8.begin(), utf8.end());
    return ox::new_preference_book(rust::Slice<const std::uint8_t>(bytes.data(), bytes.size()));
}

// Every setting away from its default and in its range, field by field, so that a new one has to join.
ox::SceneSettings everySettingChanged()
{
    return ox::SceneSettings{
        .clouds = { .enabled = true,
          .march_steps = 16,
          .light_steps = 5,
          .density = 0.25F,
          .coverage = 0.75F,
          .pillowness = 0.5F,
          .cirrus = 0.125F,
          .powder = false,
          .scale = { 10.0F, 20.0F, 30.0F },
          .offset = { 1.0F, 2.0F, 3.0F },
          .wind = { -4.0F, 0.5F, 6.0F },
          .half_resolution = false,
          .shadows = false },
        // The file leaves the distance out: a load fits it to its scene.
        .shadows = { .enabled = false,
          .resolution = 1024,
          .cascade_count = 2,
          .pcf_radius = 4,
          .soft_edges = false,
          .strength = 0.25F,
          .distance = ox::default_scene_settings().shadows.distance,
          .split_lambda = 0.5F,
          .contact = 0.375F,
          .punctual = false },
        .sun = { .direction = { -0.5F, 0.25F, 1.0F },
          .color = { 0.5F, 0.25F, 0.75F },
          .radiance = 12.5F,
          .angular_size = 2.0F,
          .ambient = 0.75F },
        .atmosphere = { .enabled = true, .haze = 3.0F, .distance = 20.0F },
        .fog = { .enabled = true, .density = 0.75F, .height = 0.5F, .glow = 0.125F },
        .skybox = false,
        .sky_visibility = false,
        .picture = { .exposure_ev = 1.5F,
          .auto_exposure = true,
          .auto_exposure_speed = 1.25F,
          .bloom_strength = 0.125F,
          .tonemapper = ox::Tonemapper::PbrNeutral,
          .dither = false,
          .color_table_strength = 0.25F,
          .ssao_strength = 0.125F,
          .ssao_radius = 2.5F,
          .bent_normals = true,
          .reflections = { .enabled = true, .roughness = 0.25F } },
        .hdr = { .enabled = true, .paper_white = 250.0F, .peak = 1500.0F },
        .drawing = { .raster_path = ox::RasterPath::Deferred,
          .temporal = true,
          .fxaa = ox::FxaaMode::Deferred,
          .frustum_culling = false,
          .occlusion_queries = true,
          .gpu_culling = true,
          .levels_of_detail = true,
          .msaa = true,
          .vsync = false },
        .render_scale = { .scale = 0.5F, .auto_scale = true, .target_fps = 30.0F },
        .trace = { .samples_per_pixel = 2,
          .max_bounces = 3,
          .target_samples = 64,
          .clamp_sample = 10.0F,
          .lens_radius = 0.125F,
          .focus_distance = 3.0F,
          .sample_sky = false,
          .sample_emitters = false,
          .denoise = true },
        .traced_occlusion = { .shadows = true, .ambient = true, .rays_per_pixel = 4 },
        .layout = { .scene_width = 200.0F,
          .inspector_width = 400.0F,
          .profiler_height = 150.0F,
          .show_scene = false,
          .show_inspector = false,
          .show_profiler = false,
          .ui_scale = 1.25F },
    };
}

}// namespace

// A setting one direction forgets would come back at its default, in the engine's structs or in the next file.
TEST(UserSettingsUnit, EverySharedSettingGoesIntoTheEngineAndBack)
{
    const ScopedTempDir dir("shared-settings");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path theirs = dir.path() / "theirs";
    const std::filesystem::path ours = dir.path() / "ours";
    const ox::SceneSettings wanted = everySettingChanged();
    ASSERT_TRUE(bookIn(theirs)->save_defaults(wanted).done);

    RenderSettings settings;
    EditorLayout layout = Kataglyphis::defaultEditorLayout();
    UserPreferences preferences(theirs);
    EXPECT_TRUE(preferences.wantLevelsOfDetail()) << "the start-up scene would load without them";
    EXPECT_FALSE(UserPreferences(ours).wantLevelsOfDetail()) << "no file asks for nothing";
    EXPECT_EQ(preferences.open(true, settings, layout), "");
    EXPECT_EQ(settings.renderer.rasterizationMode, RasterizationMode::Deferred);
    EXPECT_EQ(settings.renderer.tonemapper, Tonemapper::PbrNeutral);
    EXPECT_EQ(settings.renderer.fxaaMode, FxaaMode::Raster) << "Rust's Deferred";
    EXPECT_EQ(settings.renderer.msaaMode, MsaaMode::Four);
    EXPECT_EQ(Kataglyphis::shadowResolutionForIndex(settings.scene.shadow_map_res_index), 1024U);
    EXPECT_TRUE(settings.scene.shadow_resolution_changed) << "the renderer would keep the old maps";
    EXPECT_FALSE(layout.showProfiler);
    EXPECT_EQ(layout.uiScale, 1.25F);

    ASSERT_TRUE(UserPreferences(ours).save(settings, layout).done);
    ox::SceneSettings without_the_others = wanted;
    without_the_others.drawing.gpu_culling = false;
    EXPECT_TRUE(bookIn(ours)->read_defaults().settings == without_the_others);

    // Over the file it started from, what only the WebGPU renderer has stays too.
    ASSERT_TRUE(preferences.save(settings, layout).done);
    EXPECT_TRUE(bookIn(theirs)->read_defaults().settings == wanted);
}

TEST(UserSettingsUnit, TheProgramsOwnStartIsTheSchemasDefaults)
{
    const ScopedTempDir dir("default-settings");
    ASSERT_FALSE(dir.path().empty());
    ASSERT_TRUE(UserPreferences(dir.path()).save(RenderSettings{}, Kataglyphis::defaultEditorLayout()).done);
    EXPECT_TRUE(bookIn(dir.path())->read_defaults().settings == ox::default_scene_settings());
}

// What a scene or the moment owns is no part of the file, and a start without the defaults takes nothing of it.
TEST(UserSettingsUnit, TheScenesAndTheMomentsSettingsStayAndAStartCanDoWithout)
{
    const ScopedTempDir dir("scene-settings");
    ASSERT_FALSE(dir.path().empty());
    ASSERT_TRUE(bookIn(dir.path())->save_defaults(everySettingChanged()).done);

    RenderSettings settings;
    settings.scene.shadow_distance = 33.0F;
    settings.scene.model_position[1] = 2.0F;
    settings.scene.camera_fov = 70.0F;
    settings.renderer.pathTracing = true;
    settings.renderer.pathTracingFurnace = true;
    settings.renderer.debug_view = DebugView::Normal;
    EditorLayout layout = Kataglyphis::defaultEditorLayout();
    UserPreferences preferences(dir.path());
    EXPECT_EQ(preferences.open(false, settings, layout), "");
    EXPECT_EQ(settings.renderer.bloom_strength, RenderSettings{}.renderer.bloom_strength);
    EXPECT_TRUE(layout == Kataglyphis::defaultEditorLayout());

    EXPECT_EQ(preferences.open(true, settings, layout), "");
    EXPECT_EQ(settings.renderer.bloom_strength, 0.125F);
    EXPECT_EQ(settings.scene.shadow_distance, 33.0F);
    EXPECT_EQ(settings.scene.model_position[1], 2.0F);
    EXPECT_EQ(settings.scene.camera_fov, 70.0F);
    EXPECT_TRUE(settings.renderer.pathTracing && settings.renderer.pathTracingFurnace);
    EXPECT_EQ(settings.renderer.debug_view, DebugView::Normal);
}

TEST(UserSettingsUnit, ForgettingRemovesTheFileAndNothingOnScreen)
{
    const ScopedTempDir dir("forgotten-settings");
    ASSERT_FALSE(dir.path().empty());
    RenderSettings settings;
    settings.renderer.exposure_ev = 2.0F;
    EditorLayout layout = Kataglyphis::defaultEditorLayout();
    UserPreferences preferences(dir.path());
    EXPECT_EQ(preferences.open(true, settings, layout), "") << "no file is no problem";
    EXPECT_TRUE(std::filesystem::is_empty(dir.path())) << "nothing is saved before the user asks";
    const PreferencesAnswer saved = preferences.save(settings, layout);
    EXPECT_TRUE(saved.done);
    EXPECT_NE(saved.text.find("preferences.json"), std::string::npos) << saved.text;
    ASSERT_TRUE(std::filesystem::exists(dir.path() / "preferences.json"));
    EXPECT_TRUE(preferences.forget().done);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "preferences.json"));
    EXPECT_EQ(settings.renderer.exposure_ev, 2.0F);
}

TEST(UserSettingsUnit, AFileThatDoesNotReadIsReportedAndReplacedOnlyWhenAskedTwice)
{
    const ScopedTempDir dir("unread-settings");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path file = dir.path() / "preferences.json";
    std::ofstream(file) << "my notes";
    RenderSettings settings;
    EditorLayout layout = Kataglyphis::defaultEditorLayout();
    UserPreferences preferences(dir.path());
    const std::string problem = preferences.open(true, settings, layout);
    EXPECT_NE(problem.find("preferences.json"), std::string::npos) << "'" << problem << "'";
    EXPECT_TRUE(layout == Kataglyphis::defaultEditorLayout());
    EXPECT_FALSE(preferences.save(settings, layout).done);
    EXPECT_EQ(readFileText(file).value_or(""), "my notes");
    EXPECT_TRUE(preferences.save(settings, layout).done);
    EXPECT_NE(readFileText(file).value_or(""), "my notes");

    UserPreferences nowhere{ std::filesystem::path{} };
    const PreferencesAnswer refused = nowhere.save(settings, layout);
    EXPECT_FALSE(refused.done);
    EXPECT_FALSE(refused.text.empty()) << "the status bar would say nothing";
}

TEST(SettingsHistoryUnit, AChangeIsTakenBackAndMadeAgain)
{
    SettingsHistory steps;
    RenderSettings settings;
    steps.observe(settings, false);
    EXPECT_FALSE(steps.canUndo() || steps.canRedo());

    settings.renderer.bloom_strength = 0.75F;
    settings.renderer.msaaMode = MsaaMode::Four;
    settings.renderer.traced_shadows = true;
    settings.renderer.pathTracing = true;
    settings.renderer.pathTracingFurnace = true;
    settings.renderer.debug_view = DebugView::Depth;
    settings.renderer.debug_lines = 5;
    settings.scene.num_shadow_cascades = 1;
    settings.scene.shadow_distance = 90.0F;
    settings.scene.model_position[0] = 3.0F;
    settings.scene.model_rotation[1] = 45.0F;
    settings.scene.animation = { .clip = 2, .playing = false, .speed = 0.5F, .timeS = 1.5F };
    settings.scene.camera_fov = 70.0F;
    const RenderSettings changed = settings;
    steps.observe(settings, false);
    ASSERT_TRUE(steps.canUndo());

    steps.undo(settings);
    const RenderSettings start;
    EXPECT_EQ(settings.renderer.bloom_strength, start.renderer.bloom_strength);
    EXPECT_EQ(settings.renderer.msaaMode, MsaaMode::Off);
    EXPECT_FALSE(settings.renderer.traced_shadows);
    EXPECT_FALSE(settings.renderer.pathTracing || settings.renderer.raytracing);
    EXPECT_FALSE(settings.renderer.pathTracingFurnace);
    EXPECT_EQ(settings.renderer.debug_view, DebugView::Off);
    EXPECT_EQ(settings.renderer.debug_lines, 0);
    EXPECT_EQ(settings.scene.num_shadow_cascades, 3);
    EXPECT_EQ(settings.scene.shadow_distance, start.scene.shadow_distance);
    EXPECT_EQ(settings.scene.model_position[0], 0.0F);
    EXPECT_EQ(settings.scene.model_rotation[1], 0.0F);
    EXPECT_TRUE(settings.scene.shadow_resolution_changed && settings.scene.model_transform_changed)
      << "the renderer would not follow";
    EXPECT_EQ(settings.scene.animation.clip, 0U);
    EXPECT_TRUE(settings.scene.animation.playing);
    EXPECT_EQ(settings.scene.animation.timeS, 1.5F) << "the clip's time is no setting";
    EXPECT_EQ(settings.scene.camera_fov, 70.0F) << "nor is the camera";

    steps.observe(settings, false);
    EXPECT_FALSE(steps.canUndo());
    ASSERT_TRUE(steps.canRedo()) << "a step is no change of the user's";
    steps.redo(settings);
    EXPECT_EQ(settings.renderer.bloom_strength, 0.75F);
    EXPECT_TRUE(settings.renderer.pathTracing);
    EXPECT_EQ(settings.renderer.debug_view, DebugView::Depth);
    EXPECT_EQ(settings.scene.model_position[0], 3.0F);
    EXPECT_EQ(settings.scene.animation.speed, changed.scene.animation.speed);

    steps.forget();
    EXPECT_FALSE(steps.canUndo() || steps.canRedo()) << "another scene starts them over";
}

// The edits are no setting a file keeps, so they reach the undo beside the settings and not in them.
TEST(SettingsHistoryUnit, AnEditOfTheSceneIsAStepLikeASetting)
{
    SettingsHistory steps;
    RenderSettings settings;
    steps.observe(settings, false);
    settings.edits.switchSun(false);
    steps.observe(settings, false);
    ASSERT_TRUE(steps.canUndo()) << "an edit is no step";
    settings.renderer.bloom_strength = 0.75F;
    steps.observe(settings, false);
    steps.undo(settings);
    EXPECT_FALSE(settings.edits.isSunOn()) << "the step before the edit's came back with it";
    steps.undo(settings);
    EXPECT_TRUE(settings.edits.isSunOn());
    EXPECT_FALSE(steps.canUndo());
    steps.redo(settings);
    EXPECT_FALSE(settings.edits.isSunOn());
}

TEST(SettingsHistoryUnit, ADragIsOneStepAndAutosRenderScaleIsNone)
{
    SettingsHistory steps;
    RenderSettings settings;
    settings.renderer.render_scale_auto = true;
    steps.observe(settings, false);
    settings.renderer.render_scale = 0.5F;
    steps.observe(settings, false);
    EXPECT_FALSE(steps.canUndo()) << "Auto moved the scale, not the user";

    for (const float exposure : { 0.5F, 1.0F, 1.5F }) {
        settings.renderer.exposure_ev = exposure;
        steps.observe(settings, true);
        EXPECT_FALSE(steps.canUndo()) << "the drag goes on";
    }
    steps.observe(settings, false);
    settings.renderer.render_scale = 0.75F;
    steps.undo(settings);
    EXPECT_EQ(settings.renderer.exposure_ev, RenderSettings{}.renderer.exposure_ev);
    EXPECT_EQ(settings.renderer.render_scale, 0.75F) << "Auto goes on from where it is";
    EXPECT_FALSE(steps.canUndo());
}
