// The editor's values through the bridge. OxidANT's own tests hold the rows and their limits; here: that each one
// reaches the engine's material or light, and that none moves without an edit.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "GltfVariant.hpp"
#include "RepoFiles.hpp"
#include "scene/SceneEdits.hpp"
#include "shared/scene/ObjMaterial.hpp"

import kataglyphis.vulkan.gltf_loader;

namespace {

using Kataglyphis::EditableScene;
using Kataglyphis::EditRow;
using Kataglyphis::GltfLoader;
using Kataglyphis::LightNumbers;
using Kataglyphis::SceneEdits;
using Kataglyphis::TestSupport::GltfVariant;

constexpr std::size_t RICH = 0;
constexpr std::size_t PLAIN = 1;
constexpr std::size_t BULB = 0;
constexpr std::size_t STAGE = 1;

// Every layer a file can lay on a material, so that every row of the table shows.
nlohmann::json richMaterial()
{
    return nlohmann::json::parse(R"({"name":"leaf","alphaMode":"MASK","alphaCutoff":0.25,
        "emissiveFactor":[0.5,0.25,0.125],"normalTexture":{"index":0,"scale":0.5},
        "occlusionTexture":{"index":0,"strength":0.75},
        "pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,0.75,0.875],"metallicFactor":0.125,"roughnessFactor":0.5},
        "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":2.0},
            "KHR_materials_clearcoat":{"clearcoatFactor":0.5,"clearcoatRoughnessFactor":0.25},
            "KHR_materials_sheen":{"sheenColorFactor":[0.25,0.5,0.75],"sheenRoughnessFactor":0.5},
            "KHR_materials_anisotropy":{"anisotropyStrength":0.5,"anisotropyRotation":0.25},
            "KHR_materials_iridescence":{"iridescenceFactor":0.5,"iridescenceIor":1.5,"iridescenceThicknessMaximum":300},
            "KHR_materials_transmission":{"transmissionFactor":0.5},
            "KHR_materials_volume":{"thicknessFactor":0.5,"attenuationDistance":2.0,"attenuationColor":[0.5,0.75,0.25]}}})");
}

// Two parts of the rich material and one of a plain one, and a nameless bulb and a spot beside the Sun.
std::optional<GltfVariant> writeScene()
{
    return GltfVariant::create(Kataglyphis::TestSupport::repoRoot() / "Resources/Models/GltfTest/emissive_card.gltf",
      "scene_edits.gltf",
      [](nlohmann::json &gltf) {
          gltf["extensionsUsed"] = { "KHR_lights_punctual",
              "KHR_materials_emissive_strength",
              "KHR_materials_clearcoat",
              "KHR_materials_sheen",
              "KHR_materials_anisotropy",
              "KHR_materials_iridescence",
              "KHR_materials_transmission",
              "KHR_materials_volume" };
          gltf["images"] = nlohmann::json::array();
          gltf["images"].push_back({ { "uri",
            "data:image/png;base64,"
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNgYGAAAAAEAAH2FzhVAAAAAElFTkSuQmCC" } });
          gltf["textures"] = nlohmann::json::array();
          gltf["textures"].push_back({ { "source", 0 } });
          gltf["materials"] = nlohmann::json::array({ richMaterial(), nlohmann::json::object() });
          const nlohmann::json primitive = gltf["meshes"][0]["primitives"][0];
          nlohmann::json parts = nlohmann::json::array();
          for (const std::size_t material : { RICH, PLAIN, RICH }) {
              parts.push_back(primitive);
              parts.back()["material"] = material;
          }
          gltf["meshes"][0]["primitives"] = parts;
          gltf["extensions"]["KHR_lights_punctual"]["lights"] = nlohmann::json::parse(
            R"([{"type":"point","intensity":3},{"type":"directional"},{"type":"spot","name":"stage","intensity":17,
                "range":9,"color":[1,0.5,0.25],"spot":{"innerConeAngle":0.2,"outerConeAngle":0.6}}])");
          gltf["nodes"] = nlohmann::json::array({ nlohmann::json{ { "mesh", 0 } } });
          gltf["scenes"][0]["nodes"] = { 0, 1, 2, 3 };
          for (int light = 0; light < 3; ++light) {
              nlohmann::json node;
              node["extensions"]["KHR_lights_punctual"]["light"] = light;
              gltf["nodes"].push_back(node);
          }
      });
}

using MaterialBits = std::array<std::uint32_t, sizeof(ObjMaterial) / sizeof(std::uint32_t)>;
MaterialBits bitsOf(const ObjMaterial &material) { return std::bit_cast<MaterialBits>(material); }

std::size_t rowOf(const std::vector<EditRow> &rows, std::string_view label)
{
    const auto found = std::ranges::find(rows, label, &EditRow::label);
    EXPECT_NE(found, rows.end()) << "no row " << label;
    return static_cast<std::size_t>(found - rows.begin());
}

class SceneEditsUnit : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        const std::optional<GltfVariant> file = writeScene();
        ASSERT_TRUE(file.has_value()) << "could not write the scene";
        EXPECT_EQ(loader.getEditable(), nullptr) << "nothing parsed yet";
        ASSERT_TRUE(loader.parseCpu(file->string())) << loader.getParseError();
        ASSERT_NE(loader.getEditable(), nullptr);
        ASSERT_EQ(loader.getMaterials().size(), 2U);
    }

    [[nodiscard]] const EditableScene &scene() const { return *loader.getEditable(); }
    [[nodiscard]] ObjMaterial drawn(const SceneEdits &edits, std::size_t material) const
    {
        ObjMaterial now = loader.getMaterials()[material];
        edits.applyTo(now, scene(), material);
        return now;
    }
    void hold(SceneEdits &edits, std::size_t material, std::string_view label, const std::array<float, 3> &value) const
    { edits.setMaterialRow(scene(), material, rowOf(edits.materialRows(scene(), material), label), value); }

    GltfLoader loader;
};

}// namespace

TEST_F(SceneEditsUnit, APartKnowsItsMaterialAndWhatNoEditChanges)
{
    EXPECT_EQ(scene().materialOfPart(0), static_cast<int>(RICH));
    EXPECT_EQ(scene().materialOfPart(1), static_cast<int>(PLAIN));
    EXPECT_EQ(scene().materialOfPart(2), static_cast<int>(RICH));
    EXPECT_EQ(scene().materialOfPart(3), -1);
    EXPECT_EQ(scene().materialTitle(RICH), "leaf, on 2 parts");
    ASSERT_EQ(scene().materialNotes(RICH).size(), 2U);
    EXPECT_EQ(scene().materialNotes(RICH)[0], "Cut out by its alpha");
    ASSERT_EQ(scene().lightCount(), 2U) << "the directional one is the Sun";
    EXPECT_EQ(scene().lightTitle(BULB), "Light 1");
    EXPECT_EQ(scene().lightTitle(STAGE), "stage");
    EXPECT_EQ(scene().lightKind(STAGE), "Spot");
}

// The engine keeps the numbers it loaded until an edit writes them, so a reset must give those back to the bit.
TEST_F(SceneEditsUnit, WithoutAnEditAMaterialKeepsTheFilesNumbersToTheBit)
{
    for (const std::size_t material : { RICH, PLAIN }) {
        EXPECT_EQ(bitsOf(drawn(SceneEdits(), material)), bitsOf(loader.getMaterials()[material])) << material;
    }
    EXPECT_FALSE(SceneEdits().isMaterialEdited(RICH));
}

TEST_F(SceneEditsUnit, EveryRowOfAMaterialReachesTheEnginesNumbers)
{
    SceneEdits edits;
    const std::vector<EditRow> rows = edits.materialRows(scene(), RICH);
    ASSERT_GE(rows.size(), 25U) << "a layer of the file shows no rows";
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const EditRow &row = rows[index];
        EXPECT_FALSE(row.label.empty());
        EXPECT_TRUE(row.enabled) << row.label;
        EXPECT_LT(row.min, row.max) << row.label;
        const SceneEdits before = edits;
        const float wanted = row.min + 0.625F * (row.max - row.min);
        edits.setMaterialRow(scene(), RICH, index, { wanted, wanted, wanted });
        EXPECT_NE(bitsOf(drawn(edits, RICH)), bitsOf(drawn(before, RICH))) << row.label << " changes nothing";
        EXPECT_EQ(edits.changedMaterials(before), std::vector<std::size_t>{ RICH }) << row.label;
        EXPECT_NEAR(edits.materialRows(scene(), RICH)[index].value[0], wanted, 1e-4F * std::max(1.0F, wanted))
          << row.label << " does not show what it holds";
    }
    EXPECT_TRUE(edits.sameLights(SceneEdits()));
    EXPECT_FALSE(edits.isMaterialEdited(PLAIN));
    edits.resetMaterial(RICH);
    EXPECT_TRUE(edits == SceneEdits());
    EXPECT_EQ(bitsOf(drawn(edits, RICH)), bitsOf(loader.getMaterials()[RICH]));
}

// Two rows whose fields were swapped would both still change something.
TEST_F(SceneEditsUnit, ARowChangesTheFieldItIsNamedAfter)
{
    SceneEdits edits;
    hold(edits, RICH, "Base color", { 0.1F, 0.2F, 0.3F });
    hold(edits, RICH, "Alpha", { 0.4F });
    hold(edits, RICH, "Cutoff", { 0.45F });
    hold(edits, RICH, "Metallic", { 0.6F });
    hold(edits, RICH, "Roughness", { 0.7F });
    hold(edits, RICH, "Emissive", { 1.0F, 0.5F, 0.0F });
    hold(edits, RICH, "Strength", { 3.0F });
    hold(edits, RICH, "Occlusion", { 0.35F });
    hold(edits, RICH, "Normal scale", { 0.8F });
    hold(edits, RICH, "Transmission", { 0.9F });
    const ObjMaterial now = drawn(edits, RICH);
    EXPECT_EQ(now.diffuse, glm::vec3(0.1F, 0.2F, 0.3F));
    EXPECT_EQ(now.dissolve, 0.4F);
    EXPECT_EQ(now.alphaCutoff, 0.45F);
    EXPECT_EQ(now.metallic, 0.6F);
    EXPECT_EQ(now.roughness, 0.7F);
    EXPECT_NEAR(glm::distance(now.emission, glm::vec3(3.0F, 1.5F, 0.0F)), 0.0F, 1e-5F);
    EXPECT_EQ(now.occlusionStrength, 0.35F);
    EXPECT_EQ(now.normalScale, 0.8F);
    EXPECT_EQ(now.glass.x, 0.9F);
    const ObjMaterial &file = loader.getMaterials()[RICH];
    EXPECT_EQ(now.alphaMode, file.alphaMode);
    EXPECT_EQ(now.normalTextureID, file.normalTextureID);
    // What lies outside a row's limits is held at them.
    hold(edits, RICH, "Roughness", { 7.0F });
    EXPECT_EQ(drawn(edits, RICH).roughness, 1.0F);
}

TEST_F(SceneEditsUnit, ALightIsEditedSwitchedAndResetBesideTheOther)
{
    SceneEdits edits;
    EXPECT_FALSE(edits.lightNumbers(scene(), STAGE).edited) << "an untouched light keeps the clip's numbers";
    const std::vector<EditRow> rows = edits.lightRows(scene(), STAGE);
    edits.setLightRow(scene(), STAGE, rowOf(rows, "Range"), { 4.0F });
    edits.setLightRow(scene(), STAGE, rowOf(rows, "Color"), { 0.25F, 0.5F, 1.0F });
    const LightNumbers lit = edits.lightNumbers(scene(), STAGE);
    EXPECT_TRUE(lit.edited);
    EXPECT_EQ(lit.range, 4.0F);
    EXPECT_EQ(lit.intensity, 17.0F);
    EXPECT_EQ(lit.color, glm::vec3(0.25F, 0.5F, 1.0F));
    EXPECT_NEAR(lit.cosInner, std::cos(0.2F), 1e-6F);
    EXPECT_NEAR(lit.cosOuter, std::cos(0.6F), 1e-6F);
    EXPECT_FALSE(edits.sameLights(SceneEdits()));
    EXPECT_TRUE(edits.changedMaterials(SceneEdits()).empty());

    edits.switchLight(scene(), STAGE, false);
    EXPECT_TRUE(!edits.isLightOn(STAGE) && edits.isLightOn(BULB));
    EXPECT_EQ(edits.lightNumbers(scene(), STAGE).intensity, 0.0F);
    edits.switchLight(scene(), STAGE, true);
    EXPECT_EQ(edits.lightNumbers(scene(), STAGE).intensity, 17.0F) << "its values went with the switch";
    EXPECT_TRUE(edits.isLightEdited(STAGE) && !edits.isLightEdited(BULB));
    edits.resetLight(STAGE);
    EXPECT_TRUE(edits == SceneEdits());
}

// The undo keeps old copies, so a change must not reach through one into another.
TEST_F(SceneEditsUnit, ACopyStaysAsItWasWhenTheOtherChanges)
{
    SceneEdits edits;
    const SceneEdits before = edits;
    edits.switchSun(false);
    EXPECT_FALSE(edits.isSunOn());
    EXPECT_TRUE(before.isSunOn());
    EXPECT_FALSE(edits == before);
    const SceneEdits step(edits.bridged());
    edits.switchSun(true);
    EXPECT_FALSE(step.isSunOn());
    EXPECT_TRUE(edits == before);
}

TEST_F(SceneEditsUnit, WhatTheSceneDoesNotHaveIsNoEdit)
{
    SceneEdits edits;
    EXPECT_TRUE(edits.materialRows(scene(), 9).empty());
    EXPECT_TRUE(edits.lightRows(scene(), 9).empty());
    edits.setMaterialRow(scene(), 9, 0, { 0.5F });
    edits.setMaterialRow(scene(), RICH, 99, { 0.5F });
    edits.setLightRow(scene(), 9, 0, { 0.5F });
    edits.switchLight(scene(), 9, false);
    EXPECT_TRUE(edits == SceneEdits());
    ObjMaterial untouched = loader.getMaterials()[PLAIN];
    edits.applyTo(untouched, scene(), 9);
    EXPECT_EQ(bitsOf(untouched), bitsOf(loader.getMaterials()[PLAIN]));
}
