#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <string>

namespace Kataglyphis::VulkanRendererInternals {

// The Renderer tab's switch: its section's title and the text below it.
struct LodRow
{
    std::string label;
    std::string hint;
};
[[nodiscard]] const LodRow &lodRow();

// What a frame picks its meshes' levels of detail by; one for all its passes, which must draw the same triangles.
struct LodView
{
    glm::vec3 eye{ 0.0F };
    // The pixels a unit of length covers at the picture's middle, one unit away.
    float focalPx = 0.0F;
};

// `projection` may hold a frame's jitter, which moves no level; `height` is the scene picture's.
[[nodiscard]] LodView lodView(const glm::vec3 &eye, const glm::mat4 &projection, std::uint32_t height);

// 0 for the whole mesh of this world box, moved there by `placed`, else one more than an index into its levels' errors.
[[nodiscard]] std::uint32_t pickLevel(const LodView &view,
  const glm::vec3 &boxMin,
  const glm::vec3 &boxMax,
  const glm::mat4 &placed,
  std::span<const float> errors);

}// namespace Kataglyphis::VulkanRendererInternals
