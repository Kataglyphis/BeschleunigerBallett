#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>

#include <vulkan/vulkan.hpp>

namespace Kataglyphis::VulkanRendererInternals {

// The two pyramids OxidANT's reflection_levels.slang fills, as its reflections.rs sizes them.

struct PyramidShape
{
    vk::Extent2D extent{};
    uint32_t levels{ 1 };
    friend constexpr auto operator==(const PyramidShape &, const PyramidShape &) -> bool = default;
};

// Down to one texel.
constexpr auto wholeChain(vk::Extent2D extent) -> uint32_t
{ return static_cast<uint32_t>(std::bit_width(std::max({ extent.width, extent.height, 1U }))); }

// The nearest depths over a picture of `extent`: the first level halves it.
constexpr auto nearestDepthsShape(vk::Extent2D extent) -> PyramidShape
{
    const vk::Extent2D half{ std::max(extent.width / 2U, 1U), std::max(extent.height / 2U, 1U) };
    return { half, wholeChain(half) };
}

// The lit picture's levels, the picture itself the first one; the last one's texels blur over 64 pixels.
inline constexpr uint32_t kMaxLitLevels = 7;
constexpr auto litLevelsShape(vk::Extent2D extent) -> PyramidShape
{ return { extent, std::min(wholeChain(extent), kMaxLitLevels) }; }

constexpr auto levelExtent(vk::Extent2D extent, uint32_t level) -> vk::Extent2D
{ return { std::max(extent.width >> level, 1U), std::max(extent.height >> level, 1U) }; }

}// namespace Kataglyphis::VulkanRendererInternals
