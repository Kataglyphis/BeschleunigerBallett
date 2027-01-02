// Goldens: what glass (KHR_materials_transmission) leaves of a light in its shadow, and that the path tracer counts none twice.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "GlassPictures.hpp"
// Last: it imports the engine.
#include "PathTracedPictures.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

// Towards the light: slanted, so that a pane before it stands beside the camera's view.
const glm::vec3 TO_LIGHT = glm::normalize(glm::vec3(1.0F, 0.0F, 1.0F));
constexpr glm::vec3 TINT(0.9F, 0.5F, 0.2F);
constexpr glm::vec3 BODY(0.8F, 0.4F, 0.1F);
// What a clear dielectric of index 1.5 lets through head on and at 60 degrees.
constexpr double HEAD_ON = 0.96;
constexpr double SLANTED = 0.93;
// Each card stands this far above the last, for no light goes from one to the next.
constexpr float STOREY = 20.0F;

// Something between a white card and a light, and what it leaves of each colour.
struct Between
{
    const char *name;
    Cards cards;
    glm::dvec3 left;
};

nlohmann::json white_paper() { return glass(WHITE, 0.8F, 0.0F); }

// A square across the way to the light, `away` from the card, or turned out of it by `degrees`.
nlohmann::json pane_at(float away, float degrees = 0.0F)
{
    const glm::mat4 turn = glm::rotate(glm::mat4(1.0F), glm::radians(45.0F + degrees), glm::vec3(0.0F, 1.0F, 0.0F));
    return card_node(TO_LIGHT * away, glm::vec3(turn * glm::vec4(0.9F, 0.0F, 0.0F, 0.0F)), glm::vec3(0.0F, 0.9F, 0.0F));
}

// Two skins a quarter apart, both turned outwards: one attenuation distance.
Cards body()
{
    nlohmann::json skin = with_volume(glass(WHITE, 0.0F), 0.25F);
    skin["extensions"]["KHR_materials_volume"]["attenuationDistance"] = 0.25;
    skin["extensions"]["KHR_materials_volume"]["attenuationColor"] = { BODY.r, BODY.g, BODY.b };
    return { { skin, pane_at(1.4F) }, { skin, pane_at(1.15F, 180.0F) } };
}

Cards clear_panes(int count)
{
    Cards panes;
    for (int i = 0; i < count; ++i) {
        panes.emplace_back(glass(WHITE, 0.0F), pane_at(1.0F + 0.05F * static_cast<float>(i)));
    }
    return panes;
}

// Alpha has the say on a BLEND material, even where an edited one lets light through as well.
nlohmann::json blended(nlohmann::json material)
{
    material["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.3;
    material["alphaMode"] = "BLEND";
    material["doubleSided"] = true;
    return material;
}

std::vector<Between> everything_between()
{
    const glm::dvec3 tint(TINT);
    const glm::vec3 blue(0.5F, 0.8F, 1.0F);
    nlohmann::json gilded = glass(WHITE, 0.0F);
    gilded["pbrMetallicRoughness"]["metallicFactor"] = 1.0;
    nlohmann::json unlit = glass(WHITE, 0.0F);
    unlit["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
    return {
        { "nothing", {}, glm::dvec3(1.0) },
        { "a coloured pane", { { glass(TINT, 0.0F), pane_at(1.4F) } }, tint * HEAD_ON },
        { "a pane at 60 degrees", { { glass(TINT, 0.0F), pane_at(1.4F, 60.0F) } }, tint * SLANTED },
        { "two panes",
          { { glass(TINT, 0.0F), pane_at(1.4F) }, { glass(blue, 0.0F), pane_at(1.2F) } },
          tint * glm::dvec3(blue) * HEAD_ON * HEAD_ON },
        { "half a pane", { { glass(WHITE, 0.0F, 0.5F), pane_at(1.4F) } }, glm::dvec3(0.5 * HEAD_ON) },
        { "a body", body(), glm::dvec3(BODY) * HEAD_ON * HEAD_ON },
        { "eight panes", clear_panes(8), glm::dvec3(std::pow(HEAD_ON, 8.0)) },
        { "nine panes", clear_panes(9), glm::dvec3(0.0) },
        { "a solid card behind a pane",
          { { glass(TINT, 0.0F), pane_at(1.4F) }, { white_paper(), pane_at(1.2F) } },
          glm::dvec3(0.0) },
        { "a metal", { { gilded, pane_at(1.4F) } }, glm::dvec3(0.0) },
        { "an unlit card", { { unlit, pane_at(1.4F) } }, glm::dvec3(0.0) },
        { "a BLEND card", { { blended(glass(TINT, 0.0F, 0.0F)), pane_at(1.4F) } }, glm::dvec3(0.0) },
        { "a BLEND card of glass", { { blended(glass(TINT, 0.0F)), pane_at(1.4F) } }, glm::dvec3(0.0) },
    };
}

// A white card per entry, one storey above the other, with what lies before it.
Cards storeys(const std::vector<Between> &all)
{
    Cards cards;
    for (std::size_t storey = 0; storey < all.size(); ++storey) {
        const float up = STOREY * static_cast<float>(storey);
        cards.emplace_back(white_paper(), square(2.0F, { 0.0F, up, 0.0F }));
        for (auto [material, node] : all[storey].cards) {
            node["matrix"][13] = node["matrix"][13].get<float>() + up;
            cards.emplace_back(std::move(material), std::move(node));
        }
    }
    return cards;
}

// The light in the middle of a storey's card.
glm::dvec3 light_on(EngineHarness &harness, const SkyLitMode &mode, std::size_t storey, float eye = 2.0F)
{
    harness.camera->set_camera_position(glm::vec3(0.0F, STOREY * static_cast<float>(storey), eye));
    return middle_of(picture_of(harness, mode));
}

std::vector<SkyLitMode> traced_modes(EngineHarness &harness)
{
    std::vector<SkyLitMode> modes = every_mode(harness);
    std::erase_if(modes, [](const SkyLitMode &mode) { return !mode.raytracing && !mode.pathTracing; });
    return modes;
}

// Every storey's light over that of the last open one below it, against what the glass leaves.
void expect_shadows(EngineHarness &harness, const std::vector<Between> &all, const char *light)
{
    const std::vector<SkyLitMode> modes = traced_modes(harness);
    if (modes.empty()) { GTEST_SKIP() << "no ray tracing on this device"; }
    // The light's own way to the card alone: a second bounce would see the lit side of what stands before it.
    harness.settings.renderer.pathTracingMaxBounces = 1;
    for (const SkyLitMode &mode : modes) {
        glm::dvec3 open(1.0);
        for (std::size_t storey = 0; storey < all.size(); ++storey) {
            const Between &between = all[storey];
            const glm::dvec3 lit = light_on(harness, mode, storey);
            if (between.cards.empty()) {
                open = lit;
                ASSERT_GT(std::min({ open.r, open.g, open.b }), 0.05)
                  << mode.name << ": " << light << " gives no light";
                continue;
            }
            const glm::dvec3 left = lit / open;
            GTEST_LOG_(INFO) << light << " behind " << between.name << ", " << mode.name << ": (" << left.r << ", "
                             << left.g << ", " << left.b << ") for (" << between.left.r << ", " << between.left.g
                             << ", " << between.left.b << ")";
            for (int channel = 0; channel < 3; ++channel) {
                EXPECT_NEAR(left[channel], between.left[channel], 0.003)
                  << light << " behind " << between.name << ", " << mode.name << ", channel " << channel;
            }
        }
    }
}

// A light three units up the way of each storey's card, whose range ends before the next one.
void add_lamps(nlohmann::json &gltf, const std::vector<bool> &spots)
{
    gltf["extensions"]["KHR_lights_punctual"]["lights"] = {
        { { "type", "point" }, { "intensity", 30.0 }, { "range", 8.0 } },
        { { "type", "spot" },
          { "intensity", 30.0 },
          { "range", 8.0 },
          { "spot", { { "innerConeAngle", 0.4 }, { "outerConeAngle", 0.6 } } } }
    };
    for (std::size_t storey = 0; storey < spots.size(); ++storey) {
        const glm::vec3 at = 3.0F * TO_LIGHT + glm::vec3(0.0F, STOREY * static_cast<float>(storey), 0.0F);
        nlohmann::json node;
        node["translation"] = { at.x, at.y, at.z };
        // Its -z, the way a light shines, points back at the card.
        node["rotation"] = { 0.0, std::sin(glm::radians(22.5)), 0.0, std::cos(glm::radians(22.5)) };
        node["extensions"]["KHR_lights_punctual"]["light"] = spots[storey] ? 1 : 0;
        gltf["scenes"][0]["nodes"].push_back(gltf["nodes"].size());
        gltf["nodes"].push_back(node);
    }
}

// A sheet wide enough that every way to a light leads through it.
nlohmann::json sheet(float z, bool turned = false) { return square(18.0F, { 0.0F, 0.0F, z }, turned); }

// The glass that a card is lit through, and whether a draw passes it.
struct Cover
{
    const char *name;
    Cards sheets;
    bool drawn_through;
};

std::vector<Cover> covers()
{
    const glm::vec3 warm(0.9F, 0.8F, 0.6F);
    const nlohmann::json clear = glass(warm, 0.0F);
    const nlohmann::json frosted = glass(warm, 0.5F);
    nlohmann::json block = with_volume(glass(WHITE, 0.0F), 0.2F);
    block["extensions"]["KHR_materials_volume"]["attenuationDistance"] = 0.5;
    block["extensions"]["KHR_materials_volume"]["attenuationColor"] = { 0.9, 0.6, 0.4 };
    return {
        { "a clear pane", { { clear, sheet(0.5F) } }, true },
        { "two clear panes", { { clear, sheet(0.4F) }, { clear, sheet(0.6F, true) } }, true },
        { "a frosted pane", { { frosted, sheet(0.5F) } }, false },
        { "a clear pane under a frosted one", { { clear, sheet(0.4F) }, { frosted, sheet(0.6F) } }, false },
        { "a clear body", { { block, sheet(0.6F) }, { block, sheet(0.4F, true) } }, false },
    };
}

// A warm lamp beside the view that looks down on the card from above the glass.
std::pair<nlohmann::json, nlohmann::json> lamp(float width, float glow)
{
    nlohmann::json material = glass(WHITE, 0.5F, 0.0F);
    material["emissiveFactor"] = { 1.0, 0.5, 0.25 };
    material["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] = glow;
    return { material, square(width, { 0.4F, 0.0F, 1.2F }, true) };
}

// Path traces the card from below its glass, so that every bit of glass in the picture is a shadow's.
void look_below_the_glass(EngineHarness &harness)
{
    std::ignore = choose_mode(harness, SkyLitMode{ "path traced", RasterizationMode::Forward, false, true });
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 0.35F));
    harness.settle_path_traced(SETTLE_FRAMES);
    ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
}

Cards covered_card(const Cover &cover)
{
    Cards cards = cover.sheets;
    cards.emplace_back(white_paper(), square(2.0F, glm::vec3(0.0F)));
    return cards;
}

bool is_black(const std::vector<float> &rgba)
{
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        if (i % 4U != 3U && rgba[i] != 0.0F) { return false; }
    }
    return !rgba.empty();
}

}// namespace

// The tint, the mirrored share and the way inside, and no more: the sun behind everything that can stand before it.
TEST(GoldenRender, GlassTintsTheSunsShadowInBothTracedModes)
{
    SKIP_WITHOUT_GPU();
    const std::vector<Between> all = everything_between();
    show_cards("kataglyphis_glass_before_the_sun.gltf", storeys(all), [&all](EngineHarness &harness) {
        set_sun(harness.settings.scene, TO_LIGHT);
        harness.settings.scene.directional_light_radiance = 3.0F;
        expect_shadows(harness, all, "the sun");
    });
}

// The same for the lamps, whose light may also end inside or before the glass.
TEST(GoldenRender, GlassTintsTheLampsShadowsInBothTracedModes)
{
    SKIP_WITHOUT_GPU();
    std::vector<Between> all;
    std::vector<bool> spots;
    for (const bool spot : { false, true }) {
        for (const Between &between : everything_between()) {
            const std::string name = between.name;
            if (name != "nothing" && name != "a coloured pane" && name != "a body" && name != "a BLEND card") {
                continue;
            }
            all.push_back(between);
            spots.push_back(spot);
        }
        // Behind the lamp, where it takes nothing.
        all.push_back({ "a pane past the lamp", { { glass(TINT, 0.0F), pane_at(3.5F) } }, glm::dvec3(1.0) });
        spots.push_back(spot);
    }
    show_cards(
      "kataglyphis_glass_before_lamps.gltf",
      storeys(all),
      [&all](EngineHarness &harness) { expect_shadows(harness, all, "a lamp"); },
      [&spots](nlohmann::json &gltf) { add_lamps(gltf, spots); });
}

// Raster keeps the whole shadow of glass, and so do the shadows that the deferred path traces for it.
TEST(GoldenRender, RasterKeepsTheWholeShadowOfGlass)
{
    SKIP_WITHOUT_GPU();
    const std::vector<Between> all = { { "nothing", {}, glm::dvec3(1.0) },
        { "clear glass", { { glass(WHITE, 0.0F), pane_at(1.4F) } }, glm::dvec3(0.0) } };
    show_cards("kataglyphis_glass_in_raster.gltf", storeys(all), [](EngineHarness &harness) {
        auto &scene_vars = harness.settings.scene;
        set_sun(scene_vars, TO_LIGHT);
        scene_vars.directional_light_radiance = 3.0F;
        scene_vars.cascaded_shadow_intensity = 1.0F;
        for (const bool traced : { false, true }) {
            if (traced && !harness.renderer->supportsHardwareRaytracing()) { continue; }
            harness.settings.renderer.traced_shadows = traced;
            for (const SkyLitMode &mode : every_mode(harness)) {
                if (mode.raytracing || mode.pathTracing || (traced && mode.raster != RasterizationMode::Deferred)) {
                    continue;
                }
                const std::string name = std::string(mode.name) + (traced ? ", traced shadows" : "");
                const double open = light_on(harness, mode, 0U).g;
                const double left = light_on(harness, mode, 1U).g;
                GTEST_LOG_(INFO) << name << ": " << left << " of " << open;
                ASSERT_GT(open, 0.05) << name << ": no light";
                EXPECT_LT(left, 0.01 * open) << name;
            }
        }
    });
}

// Frosted glass sends the path tracer's sun by its lobe alone, found by a bounce; a shadow ray too would count it twice.
TEST(GoldenRender, AWideFrostedPaneLightsACardOnceInBothTracedModes)
{
    SKIP_WITHOUT_GPU();
    // Off the pane's edge by more than the light slants, so the second card stands in the open.
    const std::size_t open_storey = 5;
    const Cards cards = { { white_paper(), square(2.0F, glm::vec3(0.0F)) },
        { glass(TINT, 0.6F), square(60.0F, { 0.0F, 0.0F, 1.0F }) },
        { white_paper(), square(2.0F, { 0.0F, STOREY * static_cast<float>(open_storey), 0.0F }) } };
    show_cards("kataglyphis_under_frosted_glass.gltf", cards, [](EngineHarness &harness) {
        const std::vector<SkyLitMode> modes = traced_modes(harness);
        if (modes.empty()) { GTEST_SKIP() << "no ray tracing on this device"; }
        set_sun(harness.settings.scene, glm::normalize(glm::vec3(0.2F, 0.1F, 1.0F)));
        harness.settings.scene.directional_light_radiance = 3.0F;
        harness.settings.renderer.pathTracingSamplesPerPixel = 64;
        harness.settings.renderer.pathTracingMaxBounces = 4;
        for (const SkyLitMode &mode : modes) {
            // Straight on, what the glass lets through; by its lobe, that summed over all ways (OxidANT's glass_shadows.rs).
            const glm::dvec3 expected = glm::dvec3(TINT) * (mode.pathTracing ? 0.7952 : 0.968);
            // From under the pane, so that no eye looks through it.
            const glm::dvec3 open = light_on(harness, mode, open_storey, 0.8F);
            ASSERT_GT(std::min({ open.r, open.g, open.b }), 0.05) << mode.name << ": no light";
            const glm::dvec3 left = light_on(harness, mode, 0U, 0.8F) / open;
            GTEST_LOG_(INFO) << mode.name << ": (" << left.r << ", " << left.g << ", " << left.b << ") for ("
                             << expected.r << ", " << expected.g << ", " << expected.b << ")";
            for (int channel = 0; channel < 3; ++channel) {
                EXPECT_NEAR(left[channel] / expected[channel], 1.0, 0.04) << mode.name << ", channel " << channel;
            }
        }
    });
}

// The draws that pass a pane and the bounces that go through it share one lamp, however many bounces a path has left.
TEST(GoldenRender, ADrawThroughGlassBringsNoLampsLightThatABounceBrings)
{
    SKIP_WITHOUT_GPU();
    for (const Cover &cover : covers()) {
        SCOPED_TRACE("a lamp over " + std::string(cover.name));
        Cards cards = covered_card(cover);
        cards.push_back(lamp(1.0F, 12.0F));
        show_cards("kataglyphis_a_lamp_over_glass.gltf", cards, [&cover](EngineHarness &harness) {
            if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
            look_below_the_glass(harness);
            auto &renderer_vars = harness.settings.renderer;
            renderer_vars.pathTracingSamplesPerPixel = path_traced_samples(8, 2);
            const int history = path_traced_history(12, 4);
            // A path from the card needs a bounce for each sheet on the way and one more to meet the lamp.
            const int sheets = static_cast<int>(cover.sheets.size());
            for (const int bounces : { sheets + 1, sheets + 2, 6 }) {
                SCOPED_TRACE(std::to_string(bounces) + " bounces");
                renderer_vars.pathTracingMaxBounces = bounces;
                const bool blind = bounces == sheets + 1;
                const PicturePair pictures =
                  with_and_without(harness, renderer_vars.pathTracingSampleEmitters, blind ? 2 : history);
                if (blind) {
                    EXPECT_TRUE(is_black(pictures.with)) << "a draw found the lamp past the last bounce";
                    EXPECT_TRUE(is_black(pictures.without)) << "a path that ends before the lamp found it";
                    continue;
                }
                expect_one_mean(pictures, 0.05);
            }
        });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// What the draws are for: they find a small lamp through clear panes in every sample, a bounce in few.
TEST(GoldenRender, ASmallLampOverClearPanesIsQuieterWithTheDraws)
{
    SKIP_WITHOUT_GPU();
    for (const Cover &cover : covers()) {
        if (!cover.drawn_through) { continue; }
        SCOPED_TRACE(cover.name);
        Cards cards = covered_card(cover);
        cards.push_back(lamp(0.1F, 1200.0F));
        show_cards("kataglyphis_a_small_lamp_over_glass.gltf", cards, [](EngineHarness &harness) {
            if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
            look_below_the_glass(harness);
            harness.settings.renderer.pathTracingMaxBounces = 6;
            expect_less_noise(with_and_without(harness, harness.settings.renderer.pathTracingSampleEmitters, 4), 5.0);
        });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// As with the lamp, for the bright part of a sky over the glass.
TEST(GoldenRender, ADrawThroughGlassBringsNoSkysLightThatABounceBrings)
{
    SKIP_WITHOUT_GPU();
    const TempSkybox sky(128, [](const glm::vec3 &direction) {
        return direction.z > 0.95F ? SkyColour{ 255, 200, 100 } : SkyColour{ 60, 60, 60 };
    });
    ASSERT_TRUE(sky.written()) << "could not write the skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
    for (const Cover &cover : covers()) {
        SCOPED_TRACE("the sky over " + std::string(cover.name));
        show_cards("kataglyphis_the_sky_over_glass.gltf", covered_card(cover), [](EngineHarness &harness) {
            if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
            ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the faces did not load, so the test measures nothing";
            // The photo's bright part turns to the light's side of the sky, which is the glass's.
            set_sun(harness.settings.scene, glm::vec3(0.0F, 0.2F, 1.0F));
            harness.settings.scene.skybox_enabled = true;
            harness.settings.scene.directional_light_ambient = 1.0F;
            look_below_the_glass(harness);
            auto &renderer_vars = harness.settings.renderer;
            renderer_vars.pathTracingMaxBounces = 6;
            renderer_vars.pathTracingSamplesPerPixel = path_traced_samples(8, 2);
            expect_one_mean(
              with_and_without(harness, renderer_vars.pathTracingSampleSky, path_traced_history(12, 6)), 0.05);
        });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}
