#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace Kataglyphis {

// The one format an HDR surface has here, and the pictures before it.
inline constexpr vk::Format kHdrSurfaceFormat = vk::Format::eR16G16B16A16Sfloat;

// Linear scRGB, whose 1 is 80 nits, as OxidANT's HdrSurface::Scrgb; a surface with HDR10 alone counts as SDR.
inline std::optional<vk::SurfaceFormatKHR> hdrSurfaceFormat(const std::vector<vk::SurfaceFormatKHR> &formats)
{
    for (const auto &format : formats) {
        if (format.format == kHdrSurfaceFormat && format.colorSpace == vk::ColorSpaceKHR::eExtendedSrgbLinearEXT) {
            return format;
        }
    }
    return std::nullopt;
}

// UNORM on purpose: the shaders that write the swapchain apply linear_to_srgb themselves.
inline vk::SurfaceFormatKHR chooseBestSurfaceFormat(const std::vector<vk::SurfaceFormatKHR> &formats)
{
    // An empty list has no formats[0] to fall back on, so use the unrestricted default.
    if (formats.empty()) { return { vk::Format::eR8G8B8A8Unorm, vk::ColorSpaceKHR::eSrgbNonlinear }; }

    // the condition below means all formats are available (no restrictions)
    if (formats.size() == 1 && formats[0].format == vk::Format::eUndefined) {
        return { vk::Format::eR8G8B8A8Unorm, vk::ColorSpaceKHR::eSrgbNonlinear };
    }

    // if restricted, search for optimal format
    for (const auto &format : formats) {
        if ((format.format == vk::Format::eR8G8B8A8Unorm || format.format == vk::Format::eB8G8R8A8Unorm)
            && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
            return format;
        }
    }

    // Last resort, and how a non-capturable format reaches runtime (FormatHelper.hpp's isCapturableSwapchainFormat).
    for (const auto &format : formats) {
        if (format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) { return format; }
    }
    return formats[0];
}

// VSync on is Fifo, as the Rust renderer and the browser present; off prefers Mailbox, which does not tear, to Immediate.
inline vk::PresentModeKHR chooseBestPresentationMode(const std::vector<vk::PresentModeKHR> &presentation_modes,
  bool vsync)
{
    if (!vsync) {
        for (const vk::PresentModeKHR uncapped : { vk::PresentModeKHR::eMailbox, vk::PresentModeKHR::eImmediate }) {
            for (const vk::PresentModeKHR offered : presentation_modes) {
                if (offered == uncapped) { return uncapped; }
            }
        }
    }

    // The one mode the spec requires of every surface.
    return vk::PresentModeKHR::eFifo;
}

// The currentExtent short-circuit stays with the caller, which has the live window.
inline vk::Extent2D
  clampSwapExtent(const vk::SurfaceCapabilitiesKHR &surface_capabilities, uint32_t width, uint32_t height)
{
    vk::Extent2D new_extent{};
    new_extent.width = width;
    new_extent.height = height;

    uint32_t const min_width = surface_capabilities.minImageExtent.width;
    uint32_t const max_width = surface_capabilities.maxImageExtent.width;
    uint32_t const min_height = surface_capabilities.minImageExtent.height;
    uint32_t const max_height = surface_capabilities.maxImageExtent.height;

    new_extent.width = std::max(min_width, std::min(max_width, new_extent.width));
    new_extent.height = std::max(min_height, std::min(max_height, new_extent.height));

    return new_extent;
}

}// namespace Kataglyphis
