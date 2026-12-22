#pragma once

#include <span>

#include <glm/glm.hpp>

namespace Kataglyphis {

// Model 0's GUI transform: a translation, then rotations about Z, Y and X; a non-finite field counts as zero (FrameMath.cpp).
auto makeGuiModelTransform(std::span<const float, 3> position, std::span<const float, 3> rotationDegrees) -> glm::mat4;

}// namespace Kataglyphis
