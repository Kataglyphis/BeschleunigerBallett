// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/LevelOfDetail.hpp"

#include <algorithm>

#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/lod.h"

namespace Kataglyphis::VulkanRendererInternals {
namespace {
    namespace bridge = kataglyphis::oxidant::lod;
}// namespace

const LodRow &lodRow()
{
    static const LodRow row = [] {
        const bridge::LodRow shared = bridge::lod_row();
        return LodRow{ .label = std::string(shared.label), .hint = std::string(shared.hint) };
    }();
    return row;
}

LodView lodView(const glm::vec3 &eye, const glm::mat4 &projection, std::uint32_t height)
{
    const bridge::LodView view = bridge::lod_view({ eye.x, eye.y, eye.z }, projection[1][1], height);
    return LodView{ .eye = { view.eye[0], view.eye[1], view.eye[2] }, .focalPx = view.focal_px };
}

std::uint32_t pickLevel(const LodView &view,
  const glm::vec3 &boxMin,
  const glm::vec3 &boxMax,
  const glm::mat4 &placed,
  std::span<const float> errors)
{
    if (errors.empty()) { return 0; }
    bridge::PlacedMesh mesh{
        .min = { boxMin.x, boxMin.y, boxMin.z }, .max = { boxMax.x, boxMax.y, boxMax.z }, .placed = {}
    };
    std::copy_n(glm::value_ptr(placed), mesh.placed.size(), mesh.placed.begin());
    return bridge::pick_level(
      bridge::LodView{ .eye = { view.eye.x, view.eye.y, view.eye.z }, .focal_px = view.focalPx },
      mesh,
      rust::Slice<const float>(errors.data(), errors.size()));
}

}// namespace Kataglyphis::VulkanRendererInternals
