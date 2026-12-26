#pragma once

// Cards of glass (KHR_materials_transmission) in the dark, and what each mode shows of them. A file's last include, as it imports the engine.

#include "GoldenRenderHarness.hpp"

namespace Kataglyphis::TestSupport::GoldenRender {

using Nodes = std::vector<std::pair<std::size_t, nlohmann::json>>;
using Cards = std::vector<std::pair<nlohmann::json, nlohmann::json>>;

inline constexpr glm::vec3 WHITE(1.0F);

// A square of side `side` that faces +Z, or -Z where it is `turned`.
inline nlohmann::json square(float side, const glm::vec3 &centre, bool turned = false)
{ return card_node(centre, glm::vec3(turned ? -side : side, 0.0F, 0.0F), glm::vec3(0.0F, side, 0.0F)); }

// A surface of one colour that no light changes.
inline nlohmann::json paint(const glm::vec3 &color) { return unlit_material(glm::dvec4(glm::dvec3(color), 1.0)); }

// A dielectric of index 1.5 that lets `transmission` of its light through.
inline nlohmann::json glass(const glm::vec3 &color, float roughness, float transmission = 1.0F)
{
    nlohmann::json material;
    material["pbrMetallicRoughness"] = { { "baseColorFactor", { color.r, color.g, color.b, 1.0F } },
        { "metallicFactor", 0.0 },
        { "roughnessFactor", roughness } };
    material["extensions"]["KHR_materials_transmission"]["transmissionFactor"] = transmission;
    return material;
}

inline nlohmann::json with_volume(nlohmann::json material, float thickness)
{
    material["extensions"]["KHR_materials_volume"]["thicknessFactor"] = thickness;
    return material;
}

using GltfEdit = std::function<void(nlohmann::json &)>;

// `edit` adds what is no card.
inline std::optional<GltfVariant> write_cards(const char *file_name, const Cards &cards, const GltfEdit &edit = {})
{
    std::vector<nlohmann::json> materials;
    Nodes nodes;
    for (const auto &[material, node] : cards) {
        nodes.emplace_back(materials.size(), node);
        materials.push_back(material);
    }
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&](nlohmann::json &gltf) {
        make_card_scene(gltf, materials, nodes);
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit",
          "KHR_materials_transmission",
          "KHR_materials_volume",
          "KHR_materials_iridescence",
          "KHR_materials_emissive_strength",
          "KHR_lights_punctual" });
        if (edit) { edit(gltf); }
    });
}

// Two units off the origin at a cosine of `mu` to +Z, towards +X.
inline void look_from(EngineHarness &harness, float mu)
{
    const glm::vec3 towards_eye(std::sqrt(1.0F - mu * mu), 0.0F, mu);
    harness.camera->set_camera_position(2.0F * towards_eye);
    harness.camera->set_orientation(glm::degrees(std::atan2(-towards_eye.z, -towards_eye.x)), 0.0F);
}

// Runs `check` on the cards in the dark: no sun, no sky's light.
inline void show_cards(const char *file_name,
  const Cards &cards,
  const std::function<void(EngineHarness &)> &check,
  const GltfEdit &edit = {})
{
    const auto model = write_cards(file_name, cards, edit);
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

inline HdrPicture picture_of(EngineHarness &harness, const SkyLitMode &mode)
{ return settled_picture(harness, mode, mode.pathTracing ? path_traced_history(4, 2) : 1); }

// The mean of the square in the middle, an eighth of the picture high.
inline glm::dvec3 middle_of(const HdrPicture &picture)
{
    if (picture.rgba.empty()) {
        ADD_FAILURE() << "no frame was captured";
        return glm::dvec3(-1.0);
    }
    return glm::dvec3(mean_hdr_rgba_in_square(
      picture.rgba, picture.width, picture.width / 2U, picture.height / 2U, picture.height / 16U));
}

}// namespace Kataglyphis::TestSupport::GoldenRender
