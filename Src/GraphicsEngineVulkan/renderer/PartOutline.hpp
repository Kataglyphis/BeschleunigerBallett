#pragma once

#include <array>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

namespace Kataglyphis::VulkanRendererInternals {

/// outline.slang's uniforms.
struct OutlineUniforms
{
    // As the target stores it.
    glm::vec4 color{ 0.0F };
    // x: how many pixels wide the line is.
    glm::vec4 params{ 0.0F };
};

/// OxidANT's width of the line on a picture with `pixelsPerPoint`, in pixels.
[[nodiscard]] float outlineWidth(float pixelsPerPoint);

/// The pixels a line of `width` round the box `corners` may touch in a picture of `extent`; empty for a part out of
/// sight. `viewProjection` is the engine's own, whose y runs down.
[[nodiscard]] vk::Rect2D outlinePixels(const std::array<float, 24> &corners,
  const glm::mat4 &viewProjection,
  vk::Extent2D extent,
  float width);

}// namespace Kataglyphis::VulkanRendererInternals
