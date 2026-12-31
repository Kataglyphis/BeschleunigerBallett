module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "oxidant_bridge/settings.h"
#include "renderer/DebugView.hpp"
#include "scene/SceneEdits.hpp"

module kataglyphis.vulkan.user_settings;

import kataglyphis.vulkan.render_settings;

namespace {

namespace ox = kataglyphis::oxidant::settings;
namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;
using Axes = std::array<float, 3>;

// Each list starts with the default, which a value it does not name becomes.
constexpr std::array kTonemappers = {
    std::pair{ FrontendShared::Tonemapper::Aces, ox::Tonemapper::Aces },
    std::pair{ FrontendShared::Tonemapper::PbrNeutral, ox::Tonemapper::PbrNeutral },
    std::pair{ FrontendShared::Tonemapper::Agx, ox::Tonemapper::Agx },
};
constexpr std::array kRasterPaths = {
    std::pair{ FrontendShared::RasterizationMode::Forward, ox::RasterPath::Forward },
    std::pair{ FrontendShared::RasterizationMode::Deferred, ox::RasterPath::Deferred },
};
// Raster is Rust's Deferred, as in QualityPreset.cpp: the frames without other anti-aliasing.
constexpr std::array kFxaaModes = {
    std::pair{ FrontendShared::FxaaMode::Always, ox::FxaaMode::Always },
    std::pair{ FrontendShared::FxaaMode::Off, ox::FxaaMode::Off },
    std::pair{ FrontendShared::FxaaMode::Raster, ox::FxaaMode::Deferred },
};

template<typename Pairs, typename Ours> auto bridged(const Pairs &pairs, Ours ours)
{
    const auto found = std::ranges::find_if(pairs, [&](const auto &pair) { return pair.first == ours; });
    return found == pairs.end() ? pairs.front().second : found->second;
}

template<typename Pairs, typename Theirs> auto fromBridge(const Pairs &pairs, Theirs theirs)
{
    const auto found = std::ranges::find_if(pairs, [&](const auto &pair) { return pair.second == theirs; });
    return found == pairs.end() ? pairs.front().first : found->first;
}

Axes axes(const float (&values)[3]) { return { values[0], values[1], values[2] }; }

void put(const Axes &from, float (&to)[3]) { std::ranges::copy(from, std::begin(to)); }

std::uint32_t count(int value) { return static_cast<std::uint32_t>(std::max(value, 0)); }

ox::CloudSettings cloudsOf(const GUISceneSharedVars &scene)
{
    return ox::CloudSettings{
        .enabled = scene.clouds_enabled,
        .march_steps = scene.cloud_num_march_steps,
        .light_steps = scene.cloud_num_march_steps_to_light,
        .density = scene.cloud_density_multiplier,
        .coverage = scene.cloud_coverage_threshold,
        .pillowness = scene.cloud_pillowness,
        .cirrus = scene.cloud_cirrus_effect,
        .powder = scene.cloud_powder_effect,
        .scale = axes(scene.cloud_mesh_scale),
        .offset = axes(scene.cloud_mesh_offset),
        .wind = axes(scene.cloud_wind),
        .half_resolution = scene.cloud_half_resolution,
        .shadows = scene.cloud_shadows,
    };
}

void takeClouds(const ox::CloudSettings &clouds, GUISceneSharedVars &scene)
{
    scene.clouds_enabled = clouds.enabled;
    scene.cloud_num_march_steps = clouds.march_steps;
    scene.cloud_num_march_steps_to_light = clouds.light_steps;
    scene.cloud_density_multiplier = clouds.density;
    scene.cloud_coverage_threshold = clouds.coverage;
    scene.cloud_pillowness = clouds.pillowness;
    scene.cloud_cirrus_effect = clouds.cirrus;
    scene.cloud_powder_effect = clouds.powder;
    put(clouds.scale, scene.cloud_mesh_scale);
    put(clouds.offset, scene.cloud_mesh_offset);
    put(clouds.wind, scene.cloud_wind);
    scene.cloud_half_resolution = clouds.half_resolution;
    scene.cloud_shadows = clouds.shadows;
}

ox::ShadowSettings shadowsOf(const GUISceneSharedVars &scene)
{
    return ox::ShadowSettings{
        .enabled = scene.shadows_enabled,
        .resolution = Kataglyphis::shadowResolutionForIndex(scene.shadow_map_res_index),
        .cascade_count = count(scene.num_shadow_cascades),
        .pcf_radius = count(scene.pcf_radius),
        .soft_edges = scene.soft_shadow_edges,
        .strength = scene.cascaded_shadow_intensity,
        .distance = scene.shadow_distance,
        .split_lambda = scene.cascade_split_lambda,
        .contact = scene.contact_shadow_length,
        .punctual = scene.punctual_shadows_enabled,
    };
}

void takeShadows(const ox::ShadowSettings &shadows, GUISceneSharedVars &scene)
{
    const int resolution = Kataglyphis::shadowResolutionIndex(shadows.resolution).value_or(scene.shadow_map_res_index);
    const auto cascades = static_cast<int>(shadows.cascade_count);
    // The renderer rebuilds the cascades only on this flag, as after the Sun tab's own controls.
    if (scene.shadow_map_res_index != resolution || scene.num_shadow_cascades != cascades) {
        scene.shadow_resolution_changed = true;
    }
    scene.shadows_enabled = shadows.enabled;
    scene.shadow_map_res_index = resolution;
    scene.num_shadow_cascades = cascades;
    scene.pcf_radius = static_cast<int>(shadows.pcf_radius);
    scene.soft_shadow_edges = shadows.soft_edges;
    scene.cascaded_shadow_intensity = shadows.strength;
    scene.shadow_distance = shadows.distance;
    scene.cascade_split_lambda = shadows.split_lambda;
    scene.contact_shadow_length = shadows.contact;
    scene.punctual_shadows_enabled = shadows.punctual;
}

ox::SunSettings sunOf(const GUISceneSharedVars &scene)
{
    return ox::SunSettings{
        .direction = axes(scene.directional_light_direction),
        .color = axes(scene.directional_light_color),
        .radiance = scene.directional_light_radiance,
        .angular_size = scene.directional_light_angular_size,
        .ambient = scene.directional_light_ambient,
    };
}

void takeSun(const ox::SunSettings &sun, GUISceneSharedVars &scene)
{
    put(sun.direction, scene.directional_light_direction);
    put(sun.color, scene.directional_light_color);
    scene.directional_light_radiance = sun.radiance;
    scene.directional_light_angular_size = sun.angular_size;
    scene.directional_light_ambient = sun.ambient;
}

void takeSky(const ox::SceneSettings &kept, GUISceneSharedVars &scene)
{
    scene.skybox_enabled = kept.skybox;
    scene.sky_visibility_enabled = kept.sky_visibility;
    scene.atmosphere_enabled = kept.atmosphere.enabled;
    scene.atmosphere_haze = kept.atmosphere.haze;
    scene.atmosphere_distance = kept.atmosphere.distance;
    scene.fog_enabled = kept.fog.enabled;
    scene.fog_density = kept.fog.density;
    scene.fog_height = kept.fog.height;
    scene.fog_glow = kept.fog.glow;
}

ox::PictureSettings pictureOf(const FrontendShared::GUIRendererSharedVars &renderer)
{
    return ox::PictureSettings{
        .exposure_ev = renderer.exposure_ev,
        .auto_exposure = renderer.auto_exposure,
        .auto_exposure_speed = renderer.auto_exposure_speed,
        .bloom_strength = renderer.bloom_strength,
        .tonemapper = bridged(kTonemappers, renderer.tonemapper),
        .dither = renderer.dither,
        .color_table_strength = renderer.color_table_strength,
        .ssao_strength = renderer.ssao_strength,
        .ssao_radius = renderer.ssao_radius,
        .bent_normals = renderer.bent_normals,
        .reflections = { .enabled = renderer.reflections, .roughness = renderer.reflection_roughness },
    };
}

void takePicture(const ox::PictureSettings &picture, FrontendShared::GUIRendererSharedVars &renderer)
{
    renderer.exposure_ev = picture.exposure_ev;
    renderer.auto_exposure = picture.auto_exposure;
    renderer.auto_exposure_speed = picture.auto_exposure_speed;
    renderer.bloom_strength = picture.bloom_strength;
    renderer.tonemapper = fromBridge(kTonemappers, picture.tonemapper);
    renderer.dither = picture.dither;
    renderer.color_table_strength = picture.color_table_strength;
    renderer.ssao_strength = picture.ssao_strength;
    renderer.ssao_radius = picture.ssao_radius;
    renderer.bent_normals = picture.bent_normals;
    renderer.reflections = picture.reflections.enabled;
    renderer.reflection_roughness = picture.reflections.roughness;
}

ox::DrawSettings drawingOf(const FrontendShared::GUIRendererSharedVars &renderer, const ox::DrawSettings &kept)
{
    return ox::DrawSettings{
        .raster_path = bridged(kRasterPaths, renderer.rasterizationMode),
        .temporal = renderer.temporal_aa,
        .fxaa = bridged(kFxaaModes, renderer.fxaaMode),
        .frustum_culling = renderer.frustum_culling_enabled,
        .occlusion_queries = renderer.occlusion_culling_enabled,
        // The WebGPU renderer's alone, and handed on.
        .gpu_culling = kept.gpu_culling,
        .levels_of_detail = renderer.lod_enabled,
        .msaa = renderer.msaaMode == FrontendShared::MsaaMode::Four,
        .vsync = renderer.vsync,
    };
}

void takeDrawing(const ox::DrawSettings &drawing, FrontendShared::GUIRendererSharedVars &renderer)
{
    renderer.rasterizationMode = fromBridge(kRasterPaths, drawing.raster_path);
    renderer.temporal_aa = drawing.temporal;
    renderer.fxaaMode = fromBridge(kFxaaModes, drawing.fxaa);
    renderer.frustum_culling_enabled = drawing.frustum_culling;
    renderer.occlusion_culling_enabled = drawing.occlusion_queries;
    renderer.lod_enabled = drawing.levels_of_detail;
    renderer.msaaMode = drawing.msaa ? FrontendShared::MsaaMode::Four : FrontendShared::MsaaMode::Off;
    renderer.vsync = drawing.vsync;
}

ox::TraceSettings tracingOf(const FrontendShared::GUIRendererSharedVars &renderer)
{
    return ox::TraceSettings{
        .samples_per_pixel = count(renderer.pathTracingSamplesPerPixel),
        .max_bounces = count(renderer.pathTracingMaxBounces),
        .target_samples = count(renderer.pathTracingTargetSamples),
        .clamp_sample = renderer.pathTracingClampSample,
        .lens_radius = renderer.pathTracingLensRadius,
        .focus_distance = renderer.pathTracingFocusDistance,
        .sample_sky = renderer.pathTracingSampleSky,
        .sample_emitters = renderer.pathTracingSampleEmitters,
        .denoise = renderer.pathTracingDenoise,
    };
}

void takeTracing(const ox::TraceSettings &trace, FrontendShared::GUIRendererSharedVars &renderer)
{
    renderer.pathTracingSamplesPerPixel = static_cast<int>(trace.samples_per_pixel);
    renderer.pathTracingMaxBounces = static_cast<int>(trace.max_bounces);
    renderer.pathTracingTargetSamples = static_cast<int>(trace.target_samples);
    renderer.pathTracingClampSample = trace.clamp_sample;
    renderer.pathTracingLensRadius = trace.lens_radius;
    renderer.pathTracingFocusDistance = trace.focus_distance;
    renderer.pathTracingSampleSky = trace.sample_sky;
    renderer.pathTracingSampleEmitters = trace.sample_emitters;
    renderer.pathTracingDenoise = trace.denoise;
}

ox::TracedOcclusionSettings tracedOcclusionOf(const FrontendShared::GUIRendererSharedVars &renderer)
{
    return ox::TracedOcclusionSettings{
        .shadows = renderer.traced_shadows,
        .ambient = renderer.traced_ao,
        .rays_per_pixel = count(renderer.traced_rays_per_pixel),
    };
}

void takeTracedOcclusion(const ox::TracedOcclusionSettings &traced, FrontendShared::GUIRendererSharedVars &renderer)
{
    renderer.traced_shadows = traced.shadows;
    renderer.traced_ao = traced.ambient;
    renderer.traced_rays_per_pixel = static_cast<int>(traced.rays_per_pixel);
}

ox::LayoutSettings bridged(const Kataglyphis::EditorLayout &layout)
{
    return ox::LayoutSettings{
        .scene_width = layout.sceneWidth,
        .inspector_width = layout.inspectorWidth,
        .profiler_height = layout.profilerHeight,
        .show_scene = layout.showScene,
        .show_inspector = layout.showInspector,
        .show_profiler = layout.showProfiler,
        .ui_scale = layout.uiScale,
    };
}

Kataglyphis::EditorLayout fromBridge(const ox::LayoutSettings &layout)
{
    return Kataglyphis::EditorLayout{
        .sceneWidth = layout.scene_width,
        .inspectorWidth = layout.inspector_width,
        .profilerHeight = layout.profiler_height,
        .showScene = layout.show_scene,
        .showInspector = layout.show_inspector,
        .showProfiler = layout.show_profiler,
        .uiScale = layout.ui_scale,
    };
}

// The settings on screen in the shared schema; the layout, and what the C++ engine has no use for, are `kept`'s.
ox::SceneSettings sharedSettings(const Kataglyphis::RenderSettings &shown, const ox::SceneSettings &kept)
{
    const GUISceneSharedVars &scene = shown.scene;
    const FrontendShared::GUIRendererSharedVars &renderer = shown.renderer;
    return ox::SceneSettings{
        .clouds = cloudsOf(scene),
        .shadows = shadowsOf(scene),
        .sun = sunOf(scene),
        .atmosphere = { .enabled = scene.atmosphere_enabled,
          .haze = scene.atmosphere_haze,
          .distance = scene.atmosphere_distance },
        .fog = { .enabled = scene.fog_enabled,
          .density = scene.fog_density,
          .height = scene.fog_height,
          .glow = scene.fog_glow },
        .skybox = scene.skybox_enabled,
        .sky_visibility = scene.sky_visibility_enabled,
        .picture = pictureOf(renderer),
        .hdr = { .enabled = renderer.hdr, .paper_white = renderer.hdr_paper_white, .peak = renderer.hdr_peak },
        .drawing = drawingOf(renderer, kept.drawing),
        .render_scale = { .scale = renderer.render_scale,
          .auto_scale = renderer.render_scale_auto,
          .target_fps = renderer.render_scale_target_fps },
        .trace = tracingOf(renderer),
        .traced_occlusion = tracedOcclusionOf(renderer),
        .layout = kept.layout,
    };
}

// The way back: every shared setting but the layout, which is the editor's to take.
void takeSettings(const ox::SceneSettings &kept, Kataglyphis::RenderSettings &shown)
{
    takeClouds(kept.clouds, shown.scene);
    takeShadows(kept.shadows, shown.scene);
    takeSun(kept.sun, shown.scene);
    takeSky(kept, shown.scene);
    takePicture(kept.picture, shown.renderer);
    takeDrawing(kept.drawing, shown.renderer);
    takeTracing(kept.trace, shown.renderer);
    takeTracedOcclusion(kept.traced_occlusion, shown.renderer);
    shown.renderer.hdr = kept.hdr.enabled;
    shown.renderer.hdr_paper_white = kept.hdr.paper_white;
    shown.renderer.hdr_peak = kept.hdr.peak;
    shown.renderer.render_scale = kept.render_scale.scale;
    shown.renderer.render_scale_auto = kept.render_scale.auto_scale;
    shown.renderer.render_scale_target_fps = kept.render_scale.target_fps;
}

constexpr std::uint32_t kRayTraced = 1;
constexpr std::uint32_t kPathTraced = 2;

ox::EditorState editorState(const Kataglyphis::RenderSettings &shown)
{
    const FrontendShared::GUIRendererSharedVars &renderer = shown.renderer;
    return ox::EditorState{
        .settings = sharedSettings(shown, ox::SceneSettings{}),
        .model_position = axes(shown.scene.model_position),
        .model_rotation = axes(shown.scene.model_rotation),
        .clip = static_cast<std::uint32_t>(shown.scene.animation.clip),
        .playing = shown.scene.animation.playing,
        .speed = shown.scene.animation.speed,
        .render_mode = renderer.pathTracing ? kPathTraced : (renderer.raytracing ? kRayTraced : 0U),
        .debug_view = static_cast<std::uint32_t>(renderer.debug_view),
        .debug_lines = renderer.debug_lines,
        .furnace = renderer.pathTracingFurnace,
    };
}

void takeStep(const ox::HistoryStep &step, Kataglyphis::RenderSettings &shown)
{
    if (!step.found) { return; }
    const ox::EditorState &state = step.state;
    shown.edits = Kataglyphis::SceneEdits(*step.edits);
    takeSettings(state.settings, shown);
    if (axes(shown.scene.model_position) != state.model_position
        || axes(shown.scene.model_rotation) != state.model_rotation) {
        // The renderer moves the model only on this flag, as after the Model tab's own controls.
        shown.scene.model_transform_changed = true;
    }
    put(state.model_position, shown.scene.model_position);
    put(state.model_rotation, shown.scene.model_rotation);
    shown.scene.animation.clip = state.clip;
    shown.scene.animation.playing = state.playing;
    shown.scene.animation.speed = state.speed;
    shown.renderer.raytracing = state.render_mode == kRayTraced;
    shown.renderer.pathTracing = state.render_mode == kPathTraced;
    shown.renderer.debug_view = static_cast<Kataglyphis::VulkanRendererInternals::DebugView>(state.debug_view);
    shown.renderer.debug_lines = static_cast<std::uint8_t>(state.debug_lines);
    shown.renderer.pathTracingFurnace = state.furnace;
}

Kataglyphis::PreferencesAnswer answered(const ox::BookAnswer &answer)
{ return Kataglyphis::PreferencesAnswer{ .done = answer.done, .text = std::string(answer.text) }; }

rust::Box<ox::PreferenceBook> bookIn(const std::filesystem::path &folder)
{
    const std::u8string utf8 = folder.u8string();
    const std::vector<std::uint8_t> bytes(utf8.begin(), utf8.end());
    return ox::new_preference_book(rust::Slice<const std::uint8_t>(bytes.data(), bytes.size()));
}

}// namespace

auto Kataglyphis::defaultEditorLayout() -> EditorLayout { return fromBridge(ox::default_scene_settings().layout); }

auto Kataglyphis::userSettingsFolder() -> std::filesystem::path
{
    const auto folder = std::string(ox::user_folder());
    return std::filesystem::path(std::u8string(folder.begin(), folder.end()));
}

struct Kataglyphis::UserPreferences::Impl
{ rust::Box<ox::PreferenceBook> book; };

Kataglyphis::UserPreferences::UserPreferences(const std::filesystem::path &folder)
  : impl(std::make_unique<Impl>(Impl{ .book = bookIn(folder) }))
{}

Kataglyphis::UserPreferences::UserPreferences(UserPreferences &&) noexcept = default;
auto Kataglyphis::UserPreferences::operator=(UserPreferences &&) noexcept -> UserPreferences & = default;
Kataglyphis::UserPreferences::~UserPreferences() = default;

bool Kataglyphis::UserPreferences::wantLevelsOfDetail() const
{
    const ox::KeptSettings kept = impl->book->read_defaults();
    return kept.saved && kept.settings.drawing.levels_of_detail;
}

auto Kataglyphis::UserPreferences::open(bool takeUp, RenderSettings &settings, EditorLayout &layout) -> std::string
{
    const ox::KeptSettings kept = impl->book->read_defaults();
    if (kept.saved && takeUp) {
        // A load fits the shadows' distance to its scene, so the file has none.
        const float distance = settings.scene.shadow_distance;
        takeSettings(kept.settings, settings);
        settings.scene.shadow_distance = distance;
        layout = fromBridge(kept.settings.layout);
    }
    return std::string(kept.problem);
}

auto Kataglyphis::UserPreferences::save(const RenderSettings &settings, const EditorLayout &layout) -> PreferencesAnswer
{
    ox::SceneSettings wanted = sharedSettings(settings, impl->book->kept_defaults());
    wanted.layout = bridged(layout);
    return answered(impl->book->save_defaults(wanted));
}

auto Kataglyphis::UserPreferences::forget() -> PreferencesAnswer { return answered(impl->book->forget_defaults()); }

struct Kataglyphis::SettingsHistory::Impl
{ rust::Box<ox::SettingsHistory> steps; };

Kataglyphis::SettingsHistory::SettingsHistory()
  : impl(std::make_unique<Impl>(Impl{ .steps = ox::new_settings_history() }))
{}

Kataglyphis::SettingsHistory::SettingsHistory(SettingsHistory &&) noexcept = default;
auto Kataglyphis::SettingsHistory::operator=(SettingsHistory &&) noexcept -> SettingsHistory & = default;
Kataglyphis::SettingsHistory::~SettingsHistory() = default;

void Kataglyphis::SettingsHistory::observe(const RenderSettings &now, bool held)
{ impl->steps->observe_settings(editorState(now), now.edits.bridged(), held); }

void Kataglyphis::SettingsHistory::undo(RenderSettings &settings)
{ takeStep(impl->steps->undo_settings(editorState(settings)), settings); }

void Kataglyphis::SettingsHistory::redo(RenderSettings &settings)
{ takeStep(impl->steps->redo_settings(editorState(settings)), settings); }

bool Kataglyphis::SettingsHistory::canUndo() const { return impl->steps->can_undo_settings(); }

bool Kataglyphis::SettingsHistory::canRedo() const { return impl->steps->can_redo_settings(); }

void Kataglyphis::SettingsHistory::forget() { impl->steps->forget_steps(); }
