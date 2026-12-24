// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/HdrDisplay.hpp"

#include "oxidant_bridge/hdr_display.h"

namespace Kataglyphis::VulkanRendererInternals {

HdrShown hdrShown(float paperWhite, float peak)
{
    const kataglyphis::oxidant::hdr_display::HdrShown shown =
      kataglyphis::oxidant::hdr_display::hdr_shown(paperWhite, peak);
    return HdrShown{ .peakOverWhite = shown.peak_over_white, .surfaceWhite = shown.surface_white };
}

}// namespace Kataglyphis::VulkanRendererInternals
