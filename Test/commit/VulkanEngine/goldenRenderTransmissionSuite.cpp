// Goldens: KHR_materials_transmission, _volume and _iridescence in every mode, against what OxidANT's shaders.md says of each.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "renderer/DebugView.hpp"

// Last: it imports the engine.
#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::VulkanRendererInternals::DebugView;

namespace {

using Nodes = std::vector<std::pair<std::size_t, nlohmann::json>>;
using Cards = std::vector<std::pair<nlohmann::json, nlohmann::json>>;

constexpr glm::vec3 WHITE(1.0F);

// 1 less brdf.slang's specular albedo of a plain dielectric, integrated over its lobe: what a pane lets through.
struct LetThrough
{
    float roughness;
    float mu;
    double share;
};
constexpr std::array<LetThrough, 6> LET_THROUGH = { {
  { 0.0F, 1.0F, 0.960 },
  { 0.0F, 0.5F, 0.930 },
  { 0.3F, 1.0F, 0.961 },
  { 0.3F, 0.5F, 0.936 },
  { 0.7F, 1.0F, 0.973 },
  { 0.7F, 0.5F, 0.966 },
} };

// A square of side `side` that faces +Z, or -Z where it is `turned`.
nlohmann::json square(float side, const glm::vec3 &centre, bool turned = false)
{ return card_node(centre, glm::vec3(turned ? -side : side, 0.0F, 0.0F), glm::vec3(0.0F, side, 0.0F)); }

// A surface of one colour that no light changes.
nlohmann::json paint(const glm::vec3 &color) { return unlit_material(glm::dvec4(glm::dvec3(color), 1.0)); }

// A dielectric of index 1.5 that lets `transmission` of its light through.
nlohmann::json glass(const glm::vec3 &color, float roughness, float transmission = 1.0F)
{
    nlohmann::json material;
    material["pbrMetallicRoughness"] = { { "baseColorFactor", { color.r, color.g, color.b, 1.0F } },
        { "metallicFactor", 0.0 },
        { "roughnessFactor", roughness } };
    material["extensions"]["KHR_materials_transmission"]["transmissionFactor"] = transmission;
    return material;
}

nlohmann::json with_volume(nlohmann::json material, float thickness)
{
    material["extensions"]["KHR_materials_volume"]["thicknessFactor"] = thickness;
    return material;
}

std::optional<GltfVariant> write_cards(const char *file_name, const Cards &cards)
{
    std::vector<nlohmann::json> materials;
    Nodes nodes;
    for (const auto &[material, node] : cards) {
        nodes.emplace_back(materials.size(), node);
        materials.push_back(material);
    }
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&](nlohmann::json &gltf) {
        make_card_scene(gltf, materials, nodes);
        gltf["extensionsUsed"] = nlohmann::json::array(
          { "KHR_materials_unlit", "KHR_materials_transmission", "KHR_materials_volume", "KHR_materials_iridescence" });
    });
}

// Two units off the origin at a cosine of `mu` to +Z, towards +X.
void look_from(EngineHarness &harness, float mu)
{
    const glm::vec3 towards_eye(std::sqrt(1.0F - mu * mu), 0.0F, mu);
    harness.camera->set_camera_position(2.0F * towards_eye);
    harness.camera->set_orientation(glm::degrees(std::atan2(-towards_eye.z, -towards_eye.x)), 0.0F);
}

// Runs `check` on the cards in the dark: no sun, no sky's light.
void show_cards(const char *file_name, const Cards &cards, const std::function<void(EngineHarness &)> &check)
{
    const auto model = write_cards(file_name, cards);
    ASSERT_TRUE(model.has_value()) << "could not write the cards";
    const std::string path = model->string();
    const ScopedModelOverride scene(path.c_str());
    ScopedValidationErrorCounter validation_errors;
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.resize_window(WINDOW_WIDTH / 4, WINDOW_HEIGHT / 4);
    harness.settings.renderer.pathTracingSamplesPerPixel = 16;
    harness.settings.renderer.pathTracingMaxBounces = 8;
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 0.0F;
    harness.settings.scene.skybox_enabled = false;
    harness.camera->set_near_plane(0.1F);
    harness.camera->set_far_plane(100.0F);
    look_from(harness, 1.0F);
    harness.render_frames(WARMUP_FRAMES);
    check(harness);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0);
}

HdrPicture picture_of(EngineHarness &harness, const SkyLitMode &mode)
{ return settled_picture(harness, mode, mode.pathTracing ? path_traced_history(4, 2) : 1); }

// The mean of the square in the middle, an eighth of the picture high.
glm::dvec3 middle_of(const HdrPicture &picture)
{
    if (picture.rgba.empty()) {
        ADD_FAILURE() << "no frame was captured";
        return glm::dvec3(-1.0);
    }
    return glm::dvec3(mean_hdr_rgba_in_square(
      picture.rgba, picture.width, picture.width / 2U, picture.height / 2U, picture.height / 16U));
}

void expect_middle(const std::string &name, const HdrPicture &picture, const glm::dvec3 &expected, double room)
{
    const glm::dvec3 seen = middle_of(picture);
    GTEST_LOG_(INFO) << name << ": (" << seen.r << ", " << seen.g << ", " << seen.b << ") for (" << expected.r << ", "
                     << expected.g << ", " << expected.b << ")";
    for (int channel = 0; channel < 3; ++channel) {
        EXPECT_NEAR(seen[channel], expected[channel], room) << name << ", channel " << channel;
    }
}

void expect_middle_in_every_mode(EngineHarness &harness, const glm::dvec3 &expected, double room)
{
    for (const SkyLitMode &mode : every_mode(harness)) {
        expect_middle(mode.name, picture_of(harness, mode), expected, room);
    }
}

// The means of the middle eight rows' columns, over a square: the ray tracer dithers its rays over the rows.
std::vector<glm::vec3> middle_rows(const HdrPicture &picture)
{
    std::vector<glm::vec3> columns;
    if (picture.rgba.empty() || picture.width < picture.height) { return columns; }
    for (uint32_t x = (picture.width - picture.height) / 2U; x < (picture.width + picture.height) / 2U; ++x) {
        glm::vec3 sum(0.0F);
        for (uint32_t y = picture.height / 2U - 4U; y < picture.height / 2U + 4U; ++y) {
            const float *texel = &picture.rgba[(static_cast<std::size_t>(y) * picture.width + x) * 4U];
            sum += glm::vec3(texel[0], texel[1], texel[2]);
        }
        columns.push_back(sum / 8.0F);
    }
    return columns;
}

// Where the middle rows turn from green to red, from -1 at the square's left side to 1 at its right one.
float edge_of(const HdrPicture &picture)
{
    const std::vector<glm::vec3> columns = middle_rows(picture);
    float red = 0.0F;
    for (const glm::vec3 &column : columns) { red += column.r / std::max(column.r + column.g, 1.0e-6F); }
    return 1.0F - 2.0F * red / static_cast<float>(std::max<std::size_t>(columns.size(), 1U));
}

// A green field left of `x` and a red one right of it, at `z`.
Cards two_fields(float x, float z)
{
    return { { paint({ 0.0F, 1.0F, 0.0F }), square(40.0F, { x - 20.0F, 0.0F, z }) },
        { paint({ 1.0F, 0.0F, 0.0F }), square(40.0F, { x + 20.0F, 0.0F, z }) } };
}

Cards operator+(Cards cards, const Cards &more)
{
    cards.insert(cards.end(), more.begin(), more.end());
    return cards;
}

float worst_of(const glm::vec3 &apart) { return std::max({ std::abs(apart.r), std::abs(apart.g), std::abs(apart.b) }); }

}// namespace

// A pane shows what lies behind it in its own colour, less what it mirrors, however frosted it is.
TEST(GoldenRender, APaneShowsWhatLiesBehindItInItsColourInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const glm::vec3 behind(0.9F, 0.6F, 0.3F);
    const glm::vec3 tint(0.8F, 0.5F, 1.0F);
    for (const float roughness : { 0.0F, 0.3F, 0.7F }) {
        SCOPED_TRACE("roughness " + std::to_string(roughness));
        show_cards("kataglyphis_a_pane.gltf",
          { { glass(tint, roughness), square(3.0F, glm::vec3(0.0F)) },
            { paint(behind), square(600.0F, { 0.0F, 0.0F, -1.0F }) } },
          [&](EngineHarness &harness) {
              // In a wide picture a slanted view passes the wall's horizon, which a frosted pane would blur in.
              harness.resize_window(WINDOW_HEIGHT / 4, WINDOW_HEIGHT / 4);
              for (const LetThrough &pane : LET_THROUGH) {
                  if (pane.roughness != roughness) { continue; }
                  SCOPED_TRACE("mu " + std::to_string(pane.mu));
                  look_from(harness, pane.mu);
                  // A pixel's eye is up to 3 degrees off the centre's, where a mirror takes another percent.
                  expect_middle_in_every_mode(harness, glm::dvec3(behind * tint) * pane.share, 0.015);
              }
          });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// What a film mirrors of each colour is missing behind the pane, in raster as in the tracers.
TEST(GoldenRender, AFilmedPaneLetsTheOtherColoursThroughInEveryMode)
{
    SKIP_WITHOUT_GPU();
    nlohmann::json filmed = glass(WHITE, 0.0F);
    filmed["extensions"]["KHR_materials_iridescence"] = {
        { "iridescenceFactor", 1.0 }, { "iridescenceIor", 2.0 }, { "iridescenceThicknessMaximum", 380.0 }
    };
    show_cards("kataglyphis_a_filmed_pane.gltf",
      { { filmed, square(3.0F, glm::vec3(0.0F)) }, { paint(WHITE), square(600.0F, { 0.0F, 0.0F, -1.0F }) } },
      [](EngineHarness &harness) {
          const std::vector<SkyLitMode> modes = every_mode(harness);
          for (const float mu : { 1.0F, 0.5F }) {
              SCOPED_TRACE("mu " + std::to_string(mu));
              look_from(harness, mu);
              const glm::dvec3 forward = middle_of(picture_of(harness, modes[0]));
              const auto [least, most] = std::minmax({ forward.r, forward.g, forward.b });
              EXPECT_GT(most - least, 0.05) << "the film has no colour";
              EXPECT_LT(most, 0.99) << "the film mirrors nothing";
              for (std::size_t mode = 1; mode < modes.size(); ++mode) {
                  expect_middle(modes[mode].name, picture_of(harness, modes[mode]), forward, 0.01);
              }
          }
      });
}

// Half a pane scatters the other half like paper, and a metal lets nothing through.
TEST(GoldenRender, OnlyADielectricsDiffuseLightGoesThroughInEveryMode)
{
    SKIP_WITHOUT_GPU();
    nlohmann::json gilded = glass(WHITE, 0.3F);
    gilded["pbrMetallicRoughness"]["metallicFactor"] = 1.0;
    const std::array<std::pair<nlohmann::json, double>, 2> panes = { { { glass(WHITE, 0.3F, 0.5F), 0.5 * 0.961 },
      { gilded, 0.0 } } };
    for (const auto &[material, share] : panes) {
        SCOPED_TRACE("a share of " + std::to_string(share));
        show_cards("kataglyphis_half_a_pane.gltf",
          { { material, square(3.0F, glm::vec3(0.0F)) }, { paint(WHITE), square(600.0F, { 0.0F, 0.0F, -1.0F }) } },
          [expected = share](EngineHarness &harness) {
              expect_middle_in_every_mode(harness, glm::dvec3(expected), expected > 0.0 ? 0.015 : 0.001);
          });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// Beer and Lambert: a slab as thick as the attenuation distance leaves its colour, twice as thick the colour's square.
TEST(GoldenRender, AVolumeAbsorbsByItsThicknessInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const glm::dvec3 color(0.8, 0.4, 0.1);
    for (const float thickness : { 0.25F, 0.5F }) {
        SCOPED_TRACE("a slab " + std::to_string(thickness) + " thick");
        nlohmann::json body = with_volume(glass(WHITE, 0.0F), thickness);
        body["extensions"]["KHR_materials_volume"]["attenuationDistance"] = 0.25;
        body["extensions"]["KHR_materials_volume"]["attenuationColor"] = { color.r, color.g, color.b };
        show_cards("kataglyphis_a_slab.gltf",
          { { body, square(3.0F, glm::vec3(0.0F)) },
            { body, square(3.0F, { 0.0F, 0.0F, -thickness }, true) },
            { paint(WHITE), square(600.0F, { 0.0F, 0.0F, -1.5F }) } },
          [&](EngineHarness &harness) {
              // Head on both faces mirror four percent.
              const glm::dvec3 left = glm::pow(color, glm::dvec3(static_cast<double>(thickness) / 0.25)) * 0.96 * 0.96;
              expect_middle_in_every_mode(harness, left, 0.01);
          });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// A slab seen at a slant shifts the edge that lies against its far side, by Snell's law and alike in every mode.
TEST(GoldenRender, ASlabShiftsWhatLiesBehindItInEveryMode)
{
    SKIP_WITHOUT_GPU();
    constexpr float THICKNESS = 0.6F;
    constexpr float MU = 0.7F;
    // Where the eye's ray through the origin meets the slab's far side once Snell's law bent it.
    const float sine = std::sqrt(1.0F - MU * MU) / 1.5F;
    const Cards fields = two_fields(-THICKNESS * sine / std::sqrt(1.0F - sine * sine), -THICKNESS - 0.01F);
    show_cards("kataglyphis_two_fields.gltf", fields, [](EngineHarness &harness) {
        look_from(harness, MU);
        EXPECT_GT(std::abs(edge_of(picture_of(harness, every_mode(harness)[0]))), 0.12F) << "nothing to see";
    });
    if (IsSkipped() || HasFatalFailure()) { return; }
    const nlohmann::json body = with_volume(glass(WHITE, 0.0F), THICKNESS);
    show_cards("kataglyphis_a_slanted_slab.gltf",
      Cards{ { body, square(6.0F, glm::vec3(0.0F)) }, { body, square(6.0F, { 0.0F, 0.0F, -THICKNESS }, true) } }
        + fields,
      [](EngineHarness &harness) {
          look_from(harness, MU);
          for (const SkyLitMode &mode : every_mode(harness)) {
              const float edge = edge_of(picture_of(harness, mode));
              GTEST_LOG_(INFO) << mode.name << ": the edge at " << edge;
              EXPECT_NEAR(edge, 0.0F, 0.03F) << mode.name;
          }
      });
}

// Frosted glass blurs what lies behind it by its roughness and how far behind that is, as the path tracer does.
TEST(GoldenRender, FrostedGlassBlursWhatLiesBehindItAsThePathTracerDoes)
{
    SKIP_WITHOUT_GPU();
    struct Frost
    {
        float roughness;
        float behind;
    };
    std::vector<std::size_t> widths;
    for (const Frost &frost :
      { Frost{ 0.25F, 0.4F }, Frost{ 0.45F, 0.4F }, Frost{ 0.45F, 0.1F }, Frost{ 0.0F, 0.4F } }) {
        SCOPED_TRACE("roughness " + std::to_string(frost.roughness) + ", " + std::to_string(frost.behind) + " behind");
        show_cards("kataglyphis_a_frosted_pane.gltf",
          Cards{ { glass(WHITE, frost.roughness), square(6.0F, glm::vec3(0.0F)) } } + two_fields(0.0F, -frost.behind),
          [&widths](EngineHarness &harness) {
              const std::vector<SkyLitMode> modes = every_mode(harness);
              if (modes.size() < 4U) { GTEST_SKIP() << "The device traces no rays."; }
              const std::vector<glm::vec3> truth = middle_rows(picture_of(harness, modes[3]));
              ASSERT_FALSE(truth.empty());
              widths.push_back(static_cast<std::size_t>(std::count_if(truth.begin(), truth.end(), [](const auto &c) {
                  return std::min(c.r, c.g) > 0.1F * std::max(c.r, c.g);
              })));
              for (std::size_t mode = 0; mode < 3U; ++mode) {
                  const std::vector<glm::vec3> shown = middle_rows(picture_of(harness, modes[mode]));
                  ASSERT_EQ(shown.size(), truth.size());
                  float mean = 0.0F;
                  float worst = 0.0F;
                  for (std::size_t x = 0; x < truth.size(); ++x) {
                      const float apart = worst_of(shown[x] - truth[x]);
                      mean += apart / static_cast<float>(truth.size());
                      worst = std::max(worst, apart);
                  }
                  GTEST_LOG_(INFO) << modes[mode].name << ": " << mean << " off, " << worst << " at worst, over "
                                   << widths.back() << " columns";
                  // OxidANT's bounds: a mip's compact footprint lacks the lobe's long tails.
                  EXPECT_LT(mean, modes[mode].raytracing ? 0.03F : 0.045F) << modes[mode].name;
                  EXPECT_LT(worst, 0.15F) << modes[mode].name;
              }
          });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
    ASSERT_EQ(widths.size(), 4U);
    EXPECT_GT(widths[0], widths[3] + 6U) << "a little frost blurs nothing";
    EXPECT_GT(widths[1], widths[0]) << "more frost blurs no more";
    EXPECT_LT(widths[2], widths[1]) << "what lies nearer is no sharper";
}

// The sun behind frosted glass lights it by its transmitted lobe, in every mode alike.
TEST(GoldenRender, TheSunShinesThroughFrostedGlassInEveryMode)
{
    SKIP_WITHOUT_GPU();
    constexpr double ROUGHNESS = 0.6;
    const glm::vec3 tint(0.9F, 0.5F, 0.2F);
    show_cards("kataglyphis_a_pane_before_the_sun.gltf",
      { { glass(tint, static_cast<float>(ROUGHNESS)), square(3.0F, glm::vec3(0.0F)) } },
      [&](EngineHarness &harness) {
          const glm::dvec3 l = glm::normalize(glm::dvec3(0.2, 0.3, -0.9));
          // The reflected lobe folded down, GGX over the normals an eye on +Z sees.
          const auto density = [](const glm::dvec3 &way) {
              const glm::dvec3 h = glm::normalize(way + glm::dvec3(0.0, 0.0, 1.0));
              return Kataglyphis::Test::GoldenMetrics::ggx_distribution(h.z, ROUGHNESS) / 4.0;
          };
          // What a normal turns back up goes down too; 0.968 is LET_THROUGH's share at this roughness, head on.
          const double lobe = density(l * glm::dvec3(1.0, 1.0, -1.0)) + density(l);
          const glm::dvec3 expected = glm::dvec3(tint) * (3.0 * 0.968 * lobe);
          for (const SkyLitMode &mode : every_mode(harness)) {
              auto &scene_vars = harness.settings.scene;
              set_sun(scene_vars, glm::vec3(l));
              scene_vars.directional_light_radiance = 0.0F;
              const glm::dvec3 dark = middle_of(picture_of(harness, mode));
              scene_vars.directional_light_radiance = 3.0F;
              const glm::dvec3 own = middle_of(picture_of(harness, mode)) - dark;
              GTEST_LOG_(INFO) << mode.name << ": (" << own.r << ", " << own.g << ", " << own.b << ") for ("
                               << expected.r << ", " << expected.g << ", " << expected.b << ")";
              for (int channel = 0; channel < 3; ++channel) {
                  EXPECT_NEAR(own[channel], expected[channel], 0.05 * expected.r) << mode.name << ", " << channel;
              }
          }
      });
}

// A pane hides nothing: what lies behind it is neither culled nor lost, whichever way raster draws it.
TEST(GoldenRender, WhatLiesBehindGlassIsDrawnOnEveryRasterPath)
{
    SKIP_WITHOUT_GPU();
    const glm::vec3 behind(0.2F, 0.9F, 0.4F);
    show_cards("kataglyphis_a_card_behind_glass.gltf",
      { { glass(WHITE, 0.0F), square(3.0F, glm::vec3(0.0F)) }, { paint(behind), square(1.6F, { 0.0F, 0.0F, -0.5F }) } },
      [&](EngineHarness &harness) {
          auto &renderer_vars = harness.settings.renderer;
          for (const RasterPath &path : RASTER_PATHS) {
              draw_by(harness, path);
              const SkyLitMode mode{ path.name, path.mode, false, false };
              for (const bool culls : { false, true }) {
                  if (culls && !harness.feedback.offersOcclusionCulling) { continue; }
                  renderer_vars.occlusion_culling_enabled = culls;
                  harness.render_frames(COUNTED_FRAMES);
                  expect_middle(std::string(path.name) + (culls ? ", culled" : ""),
                    picture_of(harness, mode),
                    glm::dvec3(behind) * 0.96,
                    0.015);
              }
              renderer_vars.occlusion_culling_enabled = false;
          }
      });
}

// Of two panes raster shows the nearer one and the tracers both, and what is blended before them lies over it.
TEST(GoldenRender, PanesBehindOneAnotherLieBelowABlendedSurface)
{
    SKIP_WITHOUT_GPU();
    const auto veil = unlit_material(glm::dvec4(0.0, 0.0, 1.0, 0.25));
    for (const bool flipped : { false, true }) {
        SCOPED_TRACE(flipped ? "the far pane first" : "the near pane first");
        Cards panes = { { glass({ 1.0F, 0.0F, 0.0F }, 0.0F), square(2.0F, { 0.0F, 0.0F, 0.2F }) },
            { glass({ 0.0F, 1.0F, 0.0F }, 0.0F), square(2.0F, { 0.0F, 0.0F, -0.2F }) } };
        if (flipped) { std::swap(panes[0], panes[1]); }
        show_cards("kataglyphis_two_panes.gltf",
          panes
            + Cards{ { veil, square(2.0F, { 0.0F, 0.0F, 0.5F }) },
              { paint(WHITE), square(18.0F, { 0.0F, 0.0F, -1.0F }) } },
          [](EngineHarness &harness) {
              // The path tracer meets the veil by chance.
              for (const RasterPath &path : RASTER_PATHS) {
                  draw_by(harness, path);
                  const SkyLitMode mode{ path.name, path.mode, false, false };
                  expect_middle(path.name, picture_of(harness, mode), { 0.75 * 0.96, 0.0, 0.25 }, 0.012);
              }
              harness.useForwardRaster().msaaMode = MsaaMode::Off;
              harness.settings.renderer.ssao_strength = 0.0F;
              // No light is left behind a red pane and a green one.
              for (const SkyLitMode &mode : every_mode(harness)) {
                  if (!mode.raytracing && !mode.pathTracing) { continue; }
                  expect_middle(mode.name, picture_of(harness, mode), { 0.0, 0.0, 0.25 }, 0.02);
              }
          });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// The picture behind the glass exists while raster shows any, and a debug view shows the pane itself.
TEST(GoldenRender, ADebugViewShowsTheGlassAndNeedsNoPictureBehindIt)
{
    SKIP_WITHOUT_GPU();
    show_cards("kataglyphis_a_pane_in_a_debug_view.gltf",
      { { glass(WHITE, 0.5F), square(3.0F, glm::vec3(0.0F)) },
        { glass(WHITE, 0.9F, 0.0F), square(18.0F, { 0.0F, 0.0F, -1.0F }) } },
      [](EngineHarness &harness) {
          for (const SkyLitMode &mode : every_mode(harness)) {
              SCOPED_TRACE(mode.name);
              const bool raster = !mode.raytracing && !mode.pathTracing;
              harness.settings.renderer.debug_view = DebugView::Off;
              std::ignore = picture_of(harness, mode);
              const Kataglyphis::SceneTargetFootprint lit = harness.renderer->sceneTargetFootprint();
              EXPECT_EQ(lit.glass.images, raster ? 2U : 0U) << "the picture behind the glass and the glass's depth";
              if (!raster) { continue; }
              const vk::DeviceSize pixels = vk::DeviceSize{ lit.extent.width } * lit.extent.height;
              EXPECT_GE(lit.glass.bytes, pixels * 12U) << "eight bytes a pixel and four, without the levels";
              harness.settings.renderer.debug_view = DebugView::Roughness;
              const double shown = middle_of(picture_of(harness, mode)).r;
              EXPECT_EQ(harness.renderer->sceneTargetFootprint().glass.images, 0U);
              // The target holds the light whose sRGB code is the value.
              EXPECT_NEAR(std::pow(shown, 1.0 / 2.4) * 1.055 - 0.055, 0.5, 0.01);
          }
          harness.settings.renderer.debug_view = DebugView::Off;
      });
}
