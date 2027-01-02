// A plain translation unit: bridge headers stay in .cpp files, and PartOutline.hpp declares these.
#include "renderer/PartOutline.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <vulkan/vulkan.hpp>

#include "oxidant_bridge/scene_tools.h"

namespace Kataglyphis::VulkanRendererInternals {

namespace ox = kataglyphis::oxidant::scene_tools;

float outlineWidth(float pixelsPerPoint) { return ox::outline_width(pixelsPerPoint); }

vk::Rect2D
  outlinePixels(const std::array<float, 24> &corners, const glm::mat4 &viewProjection, vk::Extent2D extent, float width)
{
    std::array<float, 16> columns{};
    std::copy_n(glm::value_ptr(viewProjection), columns.size(), columns.begin());
    // WebGPU's y runs up.
    for (std::size_t column = 0; column < 4; ++column) { columns.at((column * 4) + 1) *= -1.0F; }
    const ox::OutlinePixels found = ox::outline_pixels(
      rust::Slice<const float>(corners.data(), corners.size()), columns, { extent.width, extent.height }, width);
    return vk::Rect2D{ vk::Offset2D{ static_cast<std::int32_t>(found.x), static_cast<std::int32_t>(found.y) },
        vk::Extent2D{ found.width, found.height } };
}

}// namespace Kataglyphis::VulkanRendererInternals
