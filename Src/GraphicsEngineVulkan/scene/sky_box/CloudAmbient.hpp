#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <glm/glm.hpp>

namespace Kataglyphis {

// Mean sky radiance over the upper and the lower hemisphere: volumetric_clouds.slang's CloudAmbient.
struct CloudAmbient
{
    glm::vec3 top{ 0.0F };
    glm::vec3 bottom{ 0.0F };
};

// aces.slang's ACES_A to ACES_E, x (a x + b) / (x (c x + d) + e); BuildIntegrity pins them to the shader's.
inline constexpr std::array<float, 5> kAcesCoefficients{ 2.51F, 0.03F, 2.43F, 0.59F, 0.14F };

// aces.slang's aces_tonemap, the display value AnalyticSky bakes its gradient through.
inline auto acesTonemap(float radiance) -> float
{
    const auto [a, b, c, d, e] = kAcesCoefficients;
    const float x = std::max(radiance, 0.0F);
    return std::clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0F, 1.0F);
}

// The switched-off sky: the navy, as post composites the clouds over it. OxidANT's sky_off builds it.
auto cloudAmbientOfDisabledSky() -> CloudAmbient;

// Square RGBA8 faces; the bridge stays out of this header, see CloudAmbient.cpp.
auto cloudAmbientOfCubemap(std::span<const unsigned char *const, 6> faces, uint32_t width, uint32_t height)
  -> CloudAmbient;

}// namespace Kataglyphis
