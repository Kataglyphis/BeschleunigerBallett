// A plain translation unit: bridge headers stay in .cpp files, and CloudAmbient.hpp declares these.
#include "scene/sky_box/CloudAmbient.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

#include "oxidant_bridge/cloud_ambient.h"

namespace Kataglyphis {

namespace {

    auto fromBridge(kataglyphis::oxidant::cloud_ambient::AmbientRadiance radiance) -> CloudAmbient
    {
        return { glm::vec3(radiance.top_r, radiance.top_g, radiance.top_b),
            glm::vec3(radiance.bottom_r, radiance.bottom_g, radiance.bottom_b) };
    }

}// namespace

auto cloudAmbientOfDisabledSky() -> CloudAmbient { return fromBridge(kataglyphis::oxidant::cloud_ambient::sky_off()); }

auto cloudAmbientOfCubemap(std::span<const unsigned char *const, 6> faces, uint32_t width, uint32_t height)
  -> CloudAmbient
{
    if (width == 0 || width != height) { return {}; }
    const std::size_t length = static_cast<std::size_t>(width) * height * 4U;
    const auto face = [&](std::size_t index) { return rust::Slice<const std::uint8_t>(faces[index], length); };
    return fromBridge(
      kataglyphis::oxidant::cloud_ambient::of_cubemap(face(0), face(1), face(2), face(3), face(4), face(5), width));
}

}// namespace Kataglyphis
