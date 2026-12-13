#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <glm/glm.hpp>

namespace Kataglyphis {

// Floats per cascade in the fit's output: the light matrix (column-major), its split and its bias scale.
inline constexpr std::size_t kCascadeFitFloatsPerCascade = 18;
// Cascades an output buffer holds; the fit refuses more than the shader reads.
inline constexpr std::size_t kCascadeFitCapacity = 8;

// One frame's inputs for OxidANT's fit; `towardLight` points at the sun, so the caller negates the travel direction.
struct CascadeFitRequest
{
    glm::mat4 view{ 1.0F };
    float fovYDeg{ 45.0F };
    float aspect{ 1.0F };
    float nearPlane{ 0.1F };
    float farPlane{ 100.0F };
    glm::vec3 towardLight{ 0.0F, 1.0F, 0.0F };
    float shadowDistance{ 0.0F };
    float splitLambda{ 0.0F };
    uint32_t resolution{ 0U };
    uint32_t cascadeCount{ 0U };
    bool hasBounds{ false };
    glm::vec3 boundsMin{ 0.0F };
    glm::vec3 boundsMax{ 0.0F };
};

// Writes `request.cascadeCount` cascades into `out`; false, with `out` untouched, when the fit refuses.
auto fitCascadesInRust(const CascadeFitRequest &request, std::span<float> out) -> bool;

}// namespace Kataglyphis
