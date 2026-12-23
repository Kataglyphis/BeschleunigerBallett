// What pose_vertices.slang reads, as OxidANT lays it out: asserts beside the bridge calls and BuildIntegrity pin it.
#pragma once

#include <array>
#include <cstdint>

#include <glm/glm.hpp>

namespace Kataglyphis {

// One vertex before it is posed, in its mesh's own space.
struct RigVertex
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec4 tangent;
    std::array<std::uint16_t, 4> joints;
    glm::vec4 weights;
};

// How one morph target at weight 1 moves one vertex.
struct RigDelta
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec3 tangent;
};

// One morph target a pose gives a weight, of its mesh's targets.
struct PoseWeight
{
    std::uint32_t target;
    float weight;
};

// The top three rows of a pose's matrix.
struct PoseMatrix
{ std::array<glm::vec4, 3> rows; };

}// namespace Kataglyphis
