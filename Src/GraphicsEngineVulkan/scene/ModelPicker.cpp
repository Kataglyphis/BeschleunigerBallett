// A plain translation unit: bridge headers stay in .cpp files, and ModelPicker.hpp declares these.
#include "scene/ModelPicker.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/gltf.h"

namespace Kataglyphis {

namespace ox = kataglyphis::oxidant::gltf;

namespace {

    std::array<float, 16> columnsOf(const glm::mat4 &matrix)
    {
        std::array<float, 16> columns{};
        std::copy_n(glm::value_ptr(matrix), columns.size(), columns.begin());
        return columns;
    }

}// namespace

struct ModelPicker::Held
{
    rust::Box<ox::ScenePicker> picker;
    /// The file's pose, for a model without a rig.
    rust::Box<ox::SceneAnimator> still;
};

ModelPicker::ModelPicker(ox::GltfModel &parsed)
  : held(std::make_unique<Held>(std::move(parsed.picker), parsed.animator->another()))
{}

ModelPicker::~ModelPicker() = default;

std::optional<PickedMesh>
  ModelPicker::pick(const PickRay &ray, const glm::mat4 &root, const ox::SceneAnimator *animator) const
{
    const ox::Pick pick = held->picker->pick({ ray.origin.x, ray.origin.y, ray.origin.z },
      { ray.toward.x, ray.toward.y, ray.toward.z },
      columnsOf(root),
      animator != nullptr ? *animator : *held->still);
    if (!pick.hit) { return std::nullopt; }
    return PickedMesh{ .part = pick.part, .instance = pick.instance, .pivot = pick.pivot };
}

std::optional<PickedPart>
  ModelPicker::locate(const PickedMesh &picked, const glm::mat4 &root, const ox::SceneAnimator *animator) const
{
    const ox::Pick pick{ .hit = true, .part = picked.part, .instance = picked.instance, .pivot = picked.pivot };
    const rust::Vec<float> corners =
      held->picker->box_corners(pick, columnsOf(root), animator != nullptr ? *animator : *held->still);
    PickedPart part{ .part = picked.part, .pivot = picked.pivot };
    if (corners.size() != part.corners.size()) { return std::nullopt; }
    std::ranges::copy(corners, part.corners.begin());
    return part;
}

glm::mat4 ModelPicker::placeOf(const PickedMesh &picked) const
{
    const ox::GltfInstance from = held->picker->place_of(
      ox::Pick{ .hit = true, .part = picked.part, .instance = picked.instance, .pivot = picked.pivot });
    glm::mat4 place(1.0F);
    for (glm::length_t row = 0; row < 3; ++row) {
        for (glm::length_t column = 0; column < 4; ++column) {
            place[column][row] = from.rows[static_cast<std::size_t>((row * 4) + column)];
        }
    }
    return place;
}

}// namespace Kataglyphis
