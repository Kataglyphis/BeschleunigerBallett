// OxidANT's quality presets through the bridge: Rust's table, High as the defaults and the start, Custom after an edit.

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

import kataglyphis.vulkan.adapter_choices;
import kataglyphis.vulkan.gui_renderer_shared_vars;
import kataglyphis.vulkan.gui_scene_shared_vars;
import kataglyphis.vulkan.quality_preset;

namespace {

using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MsaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars;
using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;

constexpr std::size_t kLow = 0;
constexpr std::size_t kMedium = 1;
constexpr std::size_t kHigh = 2;
constexpr std::size_t kUltra = 3;

struct Settings
{
    GUIRendererSharedVars renderer{};
    GUISceneSharedVars scene{};
};

Settings at(std::size_t preset)
{
    Settings settings;
    EXPECT_TRUE(Kataglyphis::applyQualityPreset(preset, settings.renderer, settings.scene)) << preset;
    return settings;
}

std::optional<std::size_t> matching(const Settings &settings)
{ return Kataglyphis::matchingQualityPreset(settings.renderer, settings.scene); }

}// namespace

// Rust's render/quality.rs, its labels in the editor's order; the Renderer tab shows them and then Custom.
TEST(QualityPresetDrift, TheRowsAreRustsAndTheEditorsDefaultsAreHigh)
{
    EXPECT_EQ(Kataglyphis::qualityPresetLabels(), (std::vector<std::string>{ "Low", "Medium", "High", "Ultra" }));
    EXPECT_EQ(matching(Settings{}), kHigh) << "High is both renderers' defaults";

    const Settings low = at(kLow);
    EXPECT_EQ(low.renderer.rasterizationMode, RasterizationMode::Deferred);
    EXPECT_EQ(low.renderer.fxaaMode, FxaaMode::Always);
    EXPECT_FALSE(low.renderer.temporal_aa);
    EXPECT_EQ(low.renderer.ssao_strength, 0.0F);
    EXPECT_EQ(low.renderer.bloom_strength, 0.0F);
    EXPECT_TRUE(low.renderer.render_scale_auto);
    EXPECT_EQ(low.renderer.render_scale, 0.75F);
    EXPECT_TRUE(low.scene.shadows_enabled);
    EXPECT_EQ(Kataglyphis::shadowResolutionForIndex(low.scene.shadow_map_res_index), 1024U);
    EXPECT_EQ(low.scene.num_shadow_cascades, 1);
    EXPECT_EQ(low.scene.pcf_radius, 1);
    EXPECT_FALSE(low.scene.soft_shadow_edges);

    const Settings medium = at(kMedium);
    EXPECT_EQ(medium.renderer.rasterizationMode, RasterizationMode::Deferred);
    EXPECT_EQ(medium.renderer.ssao_strength, GUIRendererSharedVars{}.ssao_strength);
    EXPECT_EQ(medium.renderer.bloom_strength, GUIRendererSharedVars{}.bloom_strength);
    EXPECT_FALSE(medium.renderer.temporal_aa);
    EXPECT_TRUE(medium.renderer.render_scale_auto);
    EXPECT_EQ(medium.renderer.render_scale, 1.0F);
    EXPECT_EQ(Kataglyphis::shadowResolutionForIndex(medium.scene.shadow_map_res_index), 1024U);
    EXPECT_EQ(medium.scene.num_shadow_cascades, 2);
    EXPECT_EQ(medium.scene.pcf_radius, 1);
    EXPECT_FALSE(medium.scene.soft_shadow_edges);

    const Settings ultra = at(kUltra);
    EXPECT_EQ(ultra.renderer.rasterizationMode, RasterizationMode::Forward);
    EXPECT_TRUE(ultra.renderer.temporal_aa) << "Ultra smooths over time, not from one frame";
    EXPECT_FALSE(ultra.renderer.render_scale_auto);
    EXPECT_EQ(Kataglyphis::shadowResolutionForIndex(ultra.scene.shadow_map_res_index), 4096U);
    EXPECT_EQ(ultra.scene.num_shadow_cascades, 3);
    EXPECT_EQ(ultra.scene.pcf_radius, 3);
    EXPECT_TRUE(ultra.scene.soft_shadow_edges);
}

TEST(QualityPresetUnit, EachPresetMatchesItselfAndAnEditIsCustom)
{
    for (const std::size_t preset : { kLow, kMedium, kHigh, kUltra }) { EXPECT_EQ(matching(at(preset)), preset); }

    Settings low = at(kLow);
    low.renderer.render_scale = 0.4F;
    EXPECT_EQ(matching(low), kLow) << "Auto moves the scale";
    low.renderer.bloom_strength = 0.3F;
    EXPECT_EQ(matching(low), std::nullopt);

    Settings high;
    high.renderer.render_scale = 0.9F;
    EXPECT_EQ(matching(high), std::nullopt) << "a fixed scale is compared";
    // Every other covered knob, one at a time.
    const auto edited = [](auto edit) {
        Settings settings;
        edit(settings);
        return matching(settings);
    };
    EXPECT_EQ(edited([](Settings &s) { s.renderer.rasterizationMode = RasterizationMode::Deferred; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.renderer.fxaaMode = FxaaMode::Raster; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.renderer.temporal_aa = true; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.renderer.ssao_strength = 0.5F; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.renderer.render_scale_auto = true; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.scene.shadows_enabled = false; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.scene.shadow_map_res_index = 3; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.scene.num_shadow_cascades = 2; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.scene.pcf_radius = 1; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.scene.soft_shadow_edges = false; }), std::nullopt);
    // Out of range, as a config may write: Custom, never another preset.
    EXPECT_EQ(edited([](Settings &s) { s.scene.shadow_map_res_index = 9; }), std::nullopt);
    EXPECT_EQ(edited([](Settings &s) { s.scene.num_shadow_cascades = -1; }), std::nullopt);
    // Not a preset's knobs: the strength, the target and the tonemapper keep any value.
    EXPECT_EQ(edited([](Settings &s) { s.scene.cascaded_shadow_intensity = 0.2F; }), kHigh);
    EXPECT_EQ(edited([](Settings &s) { s.renderer.render_scale_target_fps = 30.0F; }), kHigh);
    EXPECT_EQ(edited([](Settings &s) { s.renderer.msaaMode = MsaaMode::Four; }), kHigh)
      << "Rust's presets hold no MSAA";
}

TEST(QualityPresetUnit, APresetKeepsWhatItDoesNotOwnAndFlagsTheShadowRebuild)
{
    Settings settings;
    settings.renderer.render_scale_target_fps = 90.0F;
    settings.scene.cascaded_shadow_intensity = 0.3F;
    settings.scene.shadow_distance = 120.0F;
    ASSERT_TRUE(Kataglyphis::applyQualityPreset(kLow, settings.renderer, settings.scene));
    EXPECT_EQ(settings.renderer.render_scale_target_fps, 90.0F);
    EXPECT_EQ(settings.scene.cascaded_shadow_intensity, 0.3F);
    EXPECT_EQ(settings.scene.shadow_distance, 120.0F);
    EXPECT_TRUE(settings.scene.shadow_resolution_changed) << "the cascades must be rebuilt at 1024 and one cascade";

    // High from the defaults changes no shadow map, so it asks for no rebuild.
    Settings defaults;
    ASSERT_TRUE(Kataglyphis::applyQualityPreset(kHigh, defaults.renderer, defaults.scene));
    EXPECT_FALSE(defaults.scene.shadow_resolution_changed);
    EXPECT_FALSE(Kataglyphis::applyQualityPreset(4, defaults.renderer, defaults.scene)) << "Custom is no preset";
    EXPECT_EQ(matching(defaults), kHigh);
}

// Rust's for_adapter outside a browser, which the C++ editor is never in: High on every class, llvmpipe's CPU too.
TEST(QualityPresetDrift, EveryAdapterClassStartsAtRustsNativePreset)
{
    using Kataglyphis::AdapterClass;
    for (const AdapterClass type : { AdapterClass::Discrete,
           AdapterClass::Integrated,
           AdapterClass::Virtual,
           AdapterClass::Cpu,
           AdapterClass::Unknown,
           static_cast<AdapterClass>(9) }) {
        EXPECT_EQ(Kataglyphis::startupQualityPreset(type), kHigh) << Kataglyphis::adapterClassName(type);
    }

    Settings settings;
    settings.renderer.render_scale_target_fps = 45.0F;
    const std::vector<Kataglyphis::AdapterEntry> adapters{ { .label = "llvmpipe (LLVM 20.1.8, 256 bits)",
      .entryLabel = "llvmpipe (LLVM 20.1.8, 256 bits) (Vulkan)",
      .type = AdapterClass::Cpu,
      .unusableReason = {} } };
    EXPECT_EQ(Kataglyphis::applyStartupQualityPreset(adapters, 1, settings.renderer, settings.scene), std::nullopt)
      << "no adapter in use, no preset";
    EXPECT_EQ(Kataglyphis::applyStartupQualityPreset(adapters, 0, settings.renderer, settings.scene), kHigh);
    EXPECT_EQ(matching(settings), kHigh);
    EXPECT_EQ(settings.renderer.render_scale_target_fps, 45.0F) << "a preset keeps Auto's target";
    EXPECT_FALSE(settings.scene.shadow_resolution_changed) << "High from the defaults rebuilds no cascades";
}
