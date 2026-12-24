#pragma once

namespace Kataglyphis::VulkanRendererInternals {

// What an HDR surface needs besides the picture, as OxidANT's render_core::hdr_display gives it for a display's nits.
struct HdrShown
{
    // hdr_highlights' peak: the brightest the display shows, in paper whites.
    float peakOverWhite{ 1.0F };
    // hdr_surface's white: paper white on a linear scRGB surface, whose 1 is 80 nits.
    float surfaceWhite{ 1.0F };
};

[[nodiscard]] HdrShown hdrShown(float paperWhite, float peak);

}// namespace Kataglyphis::VulkanRendererInternals
