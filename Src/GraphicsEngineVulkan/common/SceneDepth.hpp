#pragma once

#include <vulkan/vulkan.hpp>

// The shaders' own file: the camera's depth is reversed, NEAR_DEPTH on the near plane to FAR_DEPTH on the far one.
#include "../../../third_party/OxidANT/shaders/common/scene_depth.slang"

// The depth tests of the passes that look through the camera; shadow maps keep 0 at the light and PipelineBuilder's.
namespace Kataglyphis {

// Strictly in front of what is there.
inline constexpr vk::CompareOp kNearer = vk::CompareOp::eGreater;
// And a depth tie goes to the last draw.
inline constexpr vk::CompareOp kNearerOrLevel = vk::CompareOp::eGreaterOrEqual;

}// namespace Kataglyphis
