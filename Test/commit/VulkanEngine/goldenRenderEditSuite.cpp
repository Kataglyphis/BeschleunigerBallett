// Goldens: what the editor's Model and Sun tabs change of a scene, in every mode, and that a reset gives it back.

#include "common/host_device_shared_vars.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "GlassPictures.hpp"

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

using Kataglyphis::EditableScene;
using Kataglyphis::EditRow;
using Kataglyphis::SceneEdits;

constexpr float CARD = 0.4F;
constexpr float CAMERA_DISTANCE = 2.0F;

// The mean of a small square round a place in the cards' plane.
glm::dvec3 shown_at(const HdrPicture &picture, float x, float y)
{
    if (picture.rgba.empty()) {
        ADD_FAILURE() << "no frame was captured";
        return glm::dvec3(-1.0);
    }
    const uint32_t column = card_column(x, CAMERA_DISTANCE, picture.width, picture.height);
    // Upwards is towards row 0, and the picture is as wide a unit as it is high.
    const uint32_t row =
      picture.height / 2U + picture.width / 2U - card_column(y, CAMERA_DISTANCE, picture.width, picture.height);
    return glm::dvec3(mean_hdr_rgba_in_square(picture.rgba, picture.width, column, row, picture.height / 32U));
}

std::size_t row_of(const std::vector<EditRow> &rows, std::string_view label)
{
    const auto found = std::ranges::find(rows, label, &EditRow::label);
    EXPECT_NE(found, rows.end()) << "no row " << label;
    return static_cast<std::size_t>(found - rows.begin());
}

void hold_material(EngineHarness &harness, std::size_t material, std::string_view label, std::array<float, 3> value)
{
    const EditableScene &scene = *harness.feedback.editable;
    SceneEdits &edits = harness.settings.edits;
    edits.setMaterialRow(scene, material, row_of(edits.materialRows(scene, material), label), value);
}

void hold_light(EngineHarness &harness, std::size_t light, std::string_view label, std::array<float, 3> value)
{
    const EditableScene &scene = *harness.feedback.editable;
    SceneEdits &edits = harness.settings.edits;
    edits.setLightRow(scene, light, row_of(edits.lightRows(scene, light), label), value);
}

nlohmann::json chalk()
{
    nlohmann::json material;
    material["pbrMetallicRoughness"] = { { "metallicFactor", 0.0 }, { "roughnessFactor", 1.0 } };
    return material;
}

// A white point light in the cards' middle, between them and the camera.
void add_bulb(nlohmann::json &gltf)
{
    gltf["extensions"]["KHR_lights_punctual"]["lights"] =
      nlohmann::json::array({ { { "type", "point" }, { "intensity", 4.0 } } });
    nlohmann::json node;
    node["translation"] = { 0.0, 0.0, 1.0 };
    node["extensions"]["KHR_lights_punctual"]["light"] = 0;
    gltf["scenes"][0]["nodes"].push_back(gltf["nodes"].size());
    gltf["nodes"].push_back(node);
}

// The accent colour of the line round a picked part, in display bytes.
constexpr std::array<int, 3> kLine{ 106, 240, 173 };

// Whether the frame shows that colour within `reach` pixels of where the camera sees `place`.
bool line_at(EngineHarness &harness, const glm::vec3 &place, int reach)
{
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    const glm::vec4 clip = harness_view_projection(harness, width, height) * glm::vec4(place, 1.0F);
    const int column = static_cast<int>((0.5F + 0.5F * clip.x / clip.w) * static_cast<float>(width));
    const int row = static_cast<int>((0.5F + 0.5F * clip.y / clip.w) * static_cast<float>(height));
    for (int y = row - reach; y <= row + reach; ++y) {
        for (int x = column - reach; x <= column + reach; ++x) {
            if (x < 0 || y < 0 || x >= static_cast<int>(width) || y >= static_cast<int>(height)) { continue; }
            const std::size_t at = (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4U;
            bool same = true;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                same = same && std::abs(static_cast<int>(frame[at + channel]) - kLine.at(channel)) < 40;
            }
            if (same) { return true; }
        }
    }
    return false;
}

void pick_at(EngineHarness &harness, const glm::vec3 &place)
{
    const glm::vec3 eye = harness.camera->get_camera_position();
    harness.scene->pick(Kataglyphis::PickRay{ .origin = eye, .toward = place - eye });
}

}// namespace

// The line goes round the whole part, covered or not, and a cut-out part has one only where it lets nothing through.
TEST(GoldenRender, APickedPartHasALineRoundItInEveryMode)
{
    SKIP_WITHOUT_GPU();

    constexpr std::size_t LEAF = 2;
    const glm::vec3 red(0.8F, 0.1F, 0.2F);
    const glm::vec3 card(-0.25F, 0.0F, 0.0F);
    const glm::vec3 leaf_place(0.3F, 0.0F, 0.0F);
    // On the rims, off their middles.
    const glm::vec3 left = card + glm::vec3(-0.5F * CARD, -0.05F, 0.0F);
    const glm::vec3 foot = card + glm::vec3(0.05F, -0.5F * CARD, 0.0F);
    const glm::vec3 covered = card + glm::vec3(0.0F, 0.5F * CARD, 0.0F);
    const glm::vec3 leaf_rim = leaf_place + glm::vec3(0.5F * CARD, 0.05F, 0.0F);
    nlohmann::json leaf = paint(red);
    leaf["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.6;
    leaf["alphaMode"] = "MASK";
    leaf["alphaCutoff"] = 0.5;
    const ScopedSyncValidation sync_validation;
    show_cards("outlined_cards.gltf",
      { { paint(red), square(CARD, card) },
        { paint(glm::vec3(0.1F, 0.2F, 0.7F)), square(0.2F, card + glm::vec3(0.0F, 0.5F * CARD, 0.1F)) },
        { leaf, square(CARD, leaf_place) } },
      [&](EngineHarness &harness) {
          ASSERT_NE(harness.feedback.editable, nullptr) << "the load published nothing to edit";
          harness.resize_window(WINDOW_WIDTH, WINDOW_HEIGHT);
          harness.gui->setOverlayVisible(true);
          // Unlit cards: one path of two segments shows them as well as many.
          harness.settings.renderer.pathTracingSamplesPerPixel = 1;
          harness.settings.renderer.pathTracingMaxBounces = 2;
          const auto outline_images = [&] { return harness.renderer->sceneTargetFootprint().outline.images; };
          const auto look_away = [&] {
              harness.scene->pick(Kataglyphis::PickRay{
                .origin = harness.camera->get_camera_position(), .toward = glm::vec3(0.0F, 1.0F, 0.0F) });
          };
          for (const SkyLitMode &mode : every_mode(harness)) {
              SCOPED_TRACE(mode.name);
              std::ignore = choose_mode(harness, mode);
              harness.render_frames(SETTLE_FRAMES);
              EXPECT_FALSE(line_at(harness, left, 6)) << "nothing is picked";
              EXPECT_EQ(outline_images(), 0U) << "pictures without a part to show";

              pick_at(harness, card);
              ASSERT_TRUE(harness.scene->pickedPart().has_value()) << "the ray met no card";
              harness.render_frames(SETTLE_FRAMES);
              EXPECT_TRUE(line_at(harness, left, 4));
              EXPECT_TRUE(line_at(harness, foot, 4));
              EXPECT_TRUE(line_at(harness, covered, 4)) << "the card before it hides the line";
              EXPECT_FALSE(line_at(harness, card, 6)) << "the line covers the part itself";
              EXPECT_FALSE(line_at(harness, leaf_rim, 6)) << "the line goes round another part as well";
              EXPECT_EQ(outline_images(), 2U);

              pick_at(harness, leaf_place);
              harness.render_frames(SETTLE_FRAMES);
              EXPECT_TRUE(line_at(harness, leaf_rim, 4));
              EXPECT_FALSE(line_at(harness, left, 6)) << "the last part kept its line";
              hold_material(harness, LEAF, "Cutoff", { 0.7F });
              harness.render_frames(SETTLE_FRAMES);
              EXPECT_FALSE(line_at(harness, leaf_rim, 6)) << "a line round what is cut away";
              harness.settings.edits.resetMaterial(LEAF);

              harness.gui->setOverlayVisible(false);
              harness.render_frames(SETTLE_FRAMES);
              EXPECT_FALSE(line_at(harness, leaf_rim, 6)) << "a hidden editor shows the line";
              harness.gui->setOverlayVisible(true);
              look_away();
          }
          // Another size remakes the pictures while frames in flight still read the old ones.
          pick_at(harness, card);
          harness.render_frames(1);
          harness.resize_window((WINDOW_WIDTH * 3) / 4, (WINDOW_HEIGHT * 3) / 4);
          harness.render_frames(SETTLE_FRAMES);
          EXPECT_TRUE(line_at(harness, left, 4));
      });
}

// Two cards share a paint, a third has its own, and a fourth is cut out below its cutoff: every pass reads the edits.
TEST(GoldenRender, AnEditedMaterialChangesItsPartsAndNoOtherInEveryMode)
{
    SKIP_WITHOUT_GPU();

    constexpr std::size_t SHARED = 0;
    constexpr std::size_t LEAF = 2;
    const glm::vec3 red(0.8F, 0.1F, 0.2F);
    const glm::vec3 blue(0.1F, 0.2F, 0.7F);
    const glm::vec3 green(0.2F, 0.6F, 0.1F);
    const glm::vec3 edited(0.3F, 0.5F, 0.9F);
    nlohmann::json leaf = paint(green);
    leaf["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.6;
    leaf["alphaMode"] = "MASK";
    leaf["alphaCutoff"] = 0.5;
    // The deferred path keeps a base color in 8 sRGB bits; one step of each channel is up to 0.0112 here.
    constexpr double ROUNDED = 1.2e-2;
    const auto off = [](const glm::dvec3 &shown, const glm::vec3 &wanted) {
        return glm::distance(shown, glm::dvec3(wanted));
    };
    show_cards(
      "edited_paint.gltf",
      { { paint(red), square(CARD, glm::vec3(-0.6F, 0.0F, 0.0F)) },
        { paint(blue), square(CARD, glm::vec3(0.0F, 0.0F, 0.0F)) },
        { leaf, square(CARD, glm::vec3(0.0F, 0.5F, 0.0F)) },
        { paint(red), square(CARD, glm::vec3(0.6F, 0.0F, 0.0F)) },
        { paint(blue), square(1.5F * CARD, glm::vec3(0.0F, 0.55F, -0.2F)) } },
      [&](EngineHarness &harness) {
          ASSERT_NE(harness.feedback.editable, nullptr) << "the load published nothing to edit";
          SceneEdits &edits = harness.settings.edits;
          for (const SkyLitMode &mode : every_mode(harness)) {
              SCOPED_TRACE(mode.name);
              const HdrPicture first = picture_of(harness, mode);
              ASSERT_LT(off(shown_at(first, -0.6F, 0.0F), red), ROUNDED);
              ASSERT_LT(off(shown_at(first, 0.0F, 0.5F), green), ROUNDED) << "the leaf is cut out as the file has it";

              hold_material(harness, SHARED, "Base color", { edited.r, edited.g, edited.b });
              const HdrPicture painted = picture_of(harness, mode);
              EXPECT_LT(off(shown_at(painted, -0.6F, 0.0F), edited), ROUNDED);
              EXPECT_LT(off(shown_at(painted, 0.6F, 0.0F), edited), ROUNDED)
                << "the material's other part kept the old one";
              EXPECT_LT(off(shown_at(painted, 0.0F, 0.0F), blue), ROUNDED) << "another material changed";

              hold_material(harness, LEAF, "Cutoff", { 0.7F });
              EXPECT_LT(off(shown_at(picture_of(harness, mode), 0.0F, 0.5F), blue), ROUNDED)
                << "the leaf still covers what is behind it";

              edits.resetMaterial(SHARED);
              edits.resetMaterial(LEAF);
              const HdrPicture reset = picture_of(harness, mode);
              EXPECT_LT(off(shown_at(reset, -0.6F, 0.0F), red), ROUNDED);
              EXPECT_LT(off(shown_at(reset, 0.0F, 0.5F), green), ROUNDED);
              if (!mode.pathTracing) { EXPECT_EQ(reset.rgba, first.rgba) << "a reset left something behind"; }
          }
      },
      [](nlohmann::json &gltf) { gltf["meshes"][3]["primitives"][0]["material"] = 0; });
}

// The light's rows are rewritten in place while frames read them, so each mode has to see the new ones.
TEST(GoldenRender, AnEditedLightShinesAsItsValuesSayInEveryMode)
{
    SKIP_WITHOUT_GPU();

    show_cards(
      "edited_light.gltf",
      { { chalk(), square(1.0F, glm::vec3(0.0F)) } },
      [](EngineHarness &harness) {
          ASSERT_NE(harness.feedback.editable, nullptr) << "the load published nothing to edit";
          ASSERT_EQ(harness.feedback.editable->lightCount(), 1U);
          SceneEdits &edits = harness.settings.edits;
          for (const SkyLitMode &mode : every_mode(harness)) {
              SCOPED_TRACE(mode.name);
              const glm::dvec3 file = middle_of(picture_of(harness, mode));
              ASSERT_GT(file.g, 0.05) << "the light does not reach the card";

              hold_light(harness, 0, "Intensity", { 1.0F });
              EXPECT_NEAR(middle_of(picture_of(harness, mode)).g, 0.25 * file.g, 0.01 * file.g);
              hold_light(harness, 0, "Color", { 1.0F, 0.5F, 0.0F });
              const glm::dvec3 amber = middle_of(picture_of(harness, mode));
              EXPECT_NEAR(amber.r, 0.25 * file.r, 0.01 * file.r);
              EXPECT_NEAR(amber.g, 0.125 * file.g, 0.01 * file.g);
              EXPECT_NEAR(amber.b, 0.0, 1e-3);

              edits.switchLight(*harness.feedback.editable, 0, false);
              EXPECT_EQ(middle_of(picture_of(harness, mode)), glm::dvec3(0.0)) << "it shines while it is off";
              edits.switchLight(*harness.feedback.editable, 0, true);
              EXPECT_NEAR(middle_of(picture_of(harness, mode)).r, amber.r, 0.01 * file.r) << "its values are gone";

              edits.resetLight(0);
              EXPECT_NEAR(middle_of(picture_of(harness, mode)).g, file.g, 0.01 * file.g);
          }
      },
      add_bulb);
}

// The computed sky takes its light from the Sun, so the switch has to reach that too.
TEST(GoldenRender, ASunThatIsOffIsOneWithoutRadianceUnderEverySky)
{
    SKIP_WITHOUT_GPU();

    show_cards("switched_sun.gltf", { { chalk(), square(1.0F, glm::vec3(0.0F)) } }, [](EngineHarness &harness) {
        auto &scene = harness.settings.scene;
        scene.directional_light_direction[0] = 0.3F;
        scene.directional_light_direction[1] = 0.5F;
        scene.directional_light_direction[2] = 0.8F;
        scene.directional_light_ambient = 0.5F;
        for (const auto &[sky, drawn, computed] : { std::tuple{ "no sky", false, false },
               std::tuple{ "photo", true, false },
               std::tuple{ "air", true, true } }) {
            scene.skybox_enabled = drawn;
            scene.atmosphere_enabled = computed;
            for (const SkyLitMode &mode : every_mode(harness)) {
                SCOPED_TRACE(std::string(sky) + ", " + mode.name);
                scene.directional_light_radiance = 0.0F;
                const HdrPicture without = picture_of(harness, mode);
                scene.directional_light_radiance = 5.0F;
                const HdrPicture shining = picture_of(harness, mode);
                harness.settings.edits.switchSun(false);
                const HdrPicture off = picture_of(harness, mode);
                harness.settings.edits.switchSun(true);
                EXPECT_GT(middle_of(shining).g, middle_of(without).g + 0.1) << "the Sun does not reach the card";
                if (mode.pathTracing) {
                    EXPECT_NEAR(middle_of(off).g, middle_of(without).g, 0.02 + 0.05 * middle_of(without).g);
                } else {
                    EXPECT_EQ(off.rgba, without.rgba);
                }
            }
        }
    });
}

// Both are copied over buffers that the frame before this one still reads.
TEST(GoldenRender, EditsAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    ScopedSyncValidation sync_validation;
    show_cards(
      "edited_every_frame.gltf",
      { { chalk(), square(1.0F, glm::vec3(0.0F)) } },
      [](EngineHarness &harness) {
          ASSERT_NE(harness.feedback.editable, nullptr) << "the load published nothing to edit";
          harness.settings.renderer.pathTracingSamplesPerPixel = 1;
          for (const SkyLitMode &mode : every_mode(harness)) {
              std::ignore = choose_mode(harness, mode);
              for (int frame = 0; frame < 6; ++frame) {
                  const float value = 0.2F + 0.1F * static_cast<float>(frame);
                  hold_material(harness, 0, "Roughness", { value });
                  hold_light(harness, 0, "Intensity", { value });
                  harness.render_frames(1);
              }
          }
      },
      add_bulb);
}
