#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>

#include <glm/glm.hpp>

#include "scene/animation/BridgeTypes.hpp"

/// \cond
namespace kataglyphis::oxidant::gltf {// Hidden from the API docs, whose labels cannot tell it from Kataglyphis.
struct GltfModel;
}// namespace kataglyphis::oxidant::gltf
/// \endcond

namespace Kataglyphis {

/// From the eye through a point of the picture; `toward` may have any length.
struct PickRay
{
    glm::vec3 origin{ 0.0F };
    glm::vec3 toward{ 0.0F };
};

/// What a click met.
struct PickedMesh
{
    /// Its range in the parse, and which of that range's instances.
    std::uint32_t part = 0;
    std::uint32_t instance = 0;
    /// Where the handles that move the model sit, in its own space.
    std::array<float, 3> pivot{};
};

/// The picked mesh where the last pose has it.
struct PickedPart
{
    std::uint32_t part = 0;
    /// The corners of its box in the world, x turning fastest.
    std::array<float, 24> corners{};
    std::array<float, 3> pivot{};
};

/// A parsed model's triangles as OxidANT keeps them for clicks, which every upload of the parse shares.
class ModelPicker
{
  public:
    /// Takes them out of the parse, so they outlive its arrays.
    explicit ModelPicker(kataglyphis::oxidant::gltf::GltfModel &parsed);
    ~ModelPicker();
    ModelPicker(const ModelPicker &) = delete;
    ModelPicker &operator=(const ModelPicker &) = delete;

    /// The nearest surface along `ray` in the model that `root` places; `animator` has its pose, null for a still one.
    [[nodiscard]] std::optional<PickedMesh>
      pick(const PickRay &ray, const glm::mat4 &root, const kataglyphis::oxidant::gltf::SceneAnimator *animator) const;
    /// Where `picked` is now; none for a mesh the model does not have.
    [[nodiscard]] std::optional<PickedPart> locate(const PickedMesh &picked,
      const glm::mat4 &root,
      const kataglyphis::oxidant::gltf::SceneAnimator *animator) const;
    /// The instance's own place in the model, before the matrix that places the model; the identity for a mesh drawn once.
    [[nodiscard]] glm::mat4 placeOf(const PickedMesh &picked) const;

  private:
    struct Held;
    std::unique_ptr<Held> held;
};

}// namespace Kataglyphis
