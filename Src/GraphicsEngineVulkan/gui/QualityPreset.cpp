module;

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "oxidant_bridge/quality.h"

module kataglyphis.vulkan.quality_preset;

import kataglyphis.vulkan.gui_renderer_shared_vars;
import kataglyphis.vulkan.gui_scene_shared_vars;

namespace {

namespace ox = kataglyphis::oxidant::quality;
namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;

// Raster is Rust's Deferred: both smooth the raster frames without other anti-aliasing, and C++ forward has no MSAA.
ox::FxaaMode bridged(FrontendShared::FxaaMode mode)
{
    switch (mode) {
    case FrontendShared::FxaaMode::Off:
        return ox::FxaaMode::Off;
    case FrontendShared::FxaaMode::Raster:
        return ox::FxaaMode::Deferred;
    case FrontendShared::FxaaMode::Always:
        return ox::FxaaMode::Always;
    }
    return ox::FxaaMode::Always;
}

FrontendShared::FxaaMode fromBridge(ox::FxaaMode mode)
{
    if (mode == ox::FxaaMode::Off) { return FrontendShared::FxaaMode::Off; }
    return mode == ox::FxaaMode::Deferred ? FrontendShared::FxaaMode::Raster : FrontendShared::FxaaMode::Always;
}

// A negative count from a config is no preset's, and must not wrap to one.
std::uint32_t count(int value) { return value < 0 ? UINT32_MAX : static_cast<std::uint32_t>(value); }

std::optional<int> shadowResolutionIndex(std::uint32_t resolution)
{
    for (int index = 0; index < kShadowMapResolutionCount; ++index) {
        if (kShadowMapResolutions[index] == resolution) { return index; }
    }
    return std::nullopt;
}

ox::QualityKnobs knobsOf(const FrontendShared::GUIRendererSharedVars &renderer, const GUISceneSharedVars &scene)
{
    const bool in_range = scene.shadow_map_res_index >= 0 && scene.shadow_map_res_index < kShadowMapResolutionCount;
    return ox::QualityKnobs{
        .raster_path = renderer.rasterizationMode == FrontendShared::RasterizationMode::Deferred
                         ? ox::RasterPath::Deferred
                         : ox::RasterPath::Forward,
        .fxaa = bridged(renderer.fxaaMode),
        .ssao_strength = renderer.ssao_strength,
        .bloom_strength = renderer.bloom_strength,
        .shadows_enabled = scene.shadows_enabled,
        .shadow_resolution = in_range ? Kataglyphis::shadowResolutionForIndex(scene.shadow_map_res_index) : 0U,
        .shadow_cascades = count(scene.num_shadow_cascades),
        .pcf_radius = count(scene.pcf_radius),
        .scale = renderer.render_scale,
        .auto_scale = renderer.render_scale_auto,
    };
}

}// namespace

auto Kataglyphis::qualityPresetLabels() -> std::vector<std::string>
{
    std::vector<std::string> labels;
    for (const ox::QualityPresetRow &row : ox::quality_presets()) {
        labels.push_back(static_cast<std::string>(row.label));
    }
    return labels;
}

auto Kataglyphis::matchingQualityPreset(const FrontendShared::GUIRendererSharedVars &renderer,
  const GUISceneSharedVars &scene) -> std::optional<std::size_t>
{
    const ox::PresetMatch found = ox::matching_preset(knobsOf(renderer, scene));
    if (found.custom) { return std::nullopt; }
    const rust::Vec<ox::QualityPresetRow> rows = ox::quality_presets();
    for (std::size_t index = 0; index < rows.size(); ++index) {
        if (rows[index].preset == found.preset) { return index; }
    }
    return std::nullopt;
}

bool Kataglyphis::applyQualityPreset(std::size_t index,
  FrontendShared::GUIRendererSharedVars &renderer,
  GUISceneSharedVars &scene)
{
    const rust::Vec<ox::QualityPresetRow> rows = ox::quality_presets();
    if (index >= rows.size()) { return false; }
    const ox::QualityKnobs &knobs = rows[index].knobs;
    const std::optional<int> resolution = shadowResolutionIndex(knobs.shadow_resolution);
    if (!resolution.has_value()) { return false; }

    renderer.rasterizationMode = knobs.raster_path == ox::RasterPath::Deferred
                                   ? FrontendShared::RasterizationMode::Deferred
                                   : FrontendShared::RasterizationMode::Forward;
    renderer.fxaaMode = fromBridge(knobs.fxaa);
    renderer.ssao_strength = knobs.ssao_strength;
    renderer.bloom_strength = knobs.bloom_strength;
    renderer.render_scale = knobs.scale;
    renderer.render_scale_auto = knobs.auto_scale;

    const auto cascades = static_cast<int>(knobs.shadow_cascades);
    // The renderer rebuilds the cascades only on this flag, as after the Sun tab's own controls.
    if (scene.shadow_map_res_index != *resolution || scene.num_shadow_cascades != cascades) {
        scene.shadow_resolution_changed = true;
    }
    scene.shadows_enabled = knobs.shadows_enabled;
    scene.shadow_map_res_index = *resolution;
    scene.num_shadow_cascades = cascades;
    scene.pcf_radius = static_cast<int>(knobs.pcf_radius);
    return true;
}
