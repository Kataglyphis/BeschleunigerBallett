#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "shared/scene/ObjMaterial.hpp"

/// \cond
namespace kataglyphis::oxidant {// Hidden from the API docs, whose labels cannot tell it from Kataglyphis.
namespace gltf {
    struct GltfModel;
}// namespace gltf
namespace edits {
    struct SceneEdits;
}// namespace edits
}// namespace kataglyphis::oxidant
/// \endcond

namespace Kataglyphis {

/// One value in an inspector: a colour, or a slider's number in `value`'s first place.
struct EditRow
{
    std::string label;
    /// Empty for none.
    std::string tooltip;
    bool isColor = false;
    std::array<float, 3> value{};
    float min = 0.0F;
    float max = 1.0F;
    std::uint32_t decimals = 0;
    /// Right after the digits.
    std::string suffix;
    /// False for one that changes nothing now.
    bool enabled = true;
};

/// What an edited light shines with; its place and its direction stay the file's or the clip's.
struct LightNumbers
{
    /// False for a light as the file has it, which keeps its own.
    bool edited = false;
    glm::vec3 color{ 1.0F };
    /// 0 while the light is off.
    float intensity = 0.0F;
    float range = 0.0F;
    float cosInner = 1.0F;
    float cosOuter = 1.0F;
};

/// What of a parsed model an editor can change, as its file has it; every upload of the parse shares it.
class EditableScene
{
  public:
    /// Takes it out of the parse, so it outlives its arrays.
    explicit EditableScene(kataglyphis::oxidant::gltf::GltfModel &parsed);
    ~EditableScene();
    EditableScene(const EditableScene &) = delete;
    EditableScene &operator=(const EditableScene &) = delete;

    /// Which of the model's materials a mesh carries, -1 for none.
    [[nodiscard]] int materialOfPart(std::uint32_t part) const;
    /// Its name and how many meshes carry it.
    [[nodiscard]] std::string materialTitle(std::size_t material) const;
    /// What no edit changes of it, a line each.
    [[nodiscard]] std::vector<std::string> materialNotes(std::size_t material) const;
    [[nodiscard]] std::size_t lightCount() const;
    [[nodiscard]] std::string lightTitle(std::size_t light) const;
    /// Point, Spot or Directional.
    [[nodiscard]] std::string lightKind(std::size_t light) const;

    struct Held;
    [[nodiscard]] const Held &bridged() const { return *held; }

  private:
    std::unique_ptr<const Held> held;
};

/// An editor's values in place of the file's, all of them OxidANT's `SceneEdits`. Copies share it until one changes.
class SceneEdits
{
  public:
    /// The scene as its file has it, under a Sun that shines.
    SceneEdits();
    /// A step of the undo.
    explicit SceneEdits(const kataglyphis::oxidant::edits::SceneEdits &bridged);

    [[nodiscard]] bool operator==(const SceneEdits &other) const;

    [[nodiscard]] std::vector<EditRow> materialRows(const EditableScene &scene, std::size_t material) const;
    /// Holds `value` in that row, within its limits.
    void setMaterialRow(const EditableScene &scene,
      std::size_t material,
      std::size_t row,
      const std::array<float, 3> &value);
    [[nodiscard]] bool isMaterialEdited(std::size_t material) const;
    void resetMaterial(std::size_t material);

    [[nodiscard]] std::vector<EditRow> lightRows(const EditableScene &scene, std::size_t light) const;
    void setLightRow(const EditableScene &scene, std::size_t light, std::size_t row, const std::array<float, 3> &value);
    [[nodiscard]] bool isLightEdited(std::size_t light) const;
    void resetLight(std::size_t light);
    [[nodiscard]] bool isLightOn(std::size_t light) const;
    /// Its values stay for when it goes on again.
    void switchLight(const EditableScene &scene, std::size_t light, bool on);
    [[nodiscard]] bool isSunOn() const;
    void switchSun(bool on);

    /// The materials that `before` held otherwise.
    [[nodiscard]] std::vector<std::size_t> changedMaterials(const SceneEdits &before) const;
    [[nodiscard]] bool sameLights(const SceneEdits &before) const;
    /// Gives `drawn` the factors its material has now; its textures and its alpha mode stay.
    void applyTo(ObjMaterial &drawn, const EditableScene &scene, std::size_t material) const;
    [[nodiscard]] LightNumbers lightNumbers(const EditableScene &scene, std::size_t light) const;

    [[nodiscard]] const kataglyphis::oxidant::edits::SceneEdits &bridged() const;

  private:
    struct Held;
    // Never null and never written while shared.
    std::shared_ptr<const Held> held;

    template<typename Change> void change(Change &&apply);
};

}// namespace Kataglyphis
