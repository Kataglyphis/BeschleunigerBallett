#pragma once

#include <cstdint>
#include <vector>

namespace Kataglyphis {

// What a mesh sends out in its own space, and where the head of its triangles lies among its model's cells.
struct MeshEmitters
{
    std::uint32_t head = 0;
    // 0 for a mesh that draws nothing.
    float light = 0.0F;
};

// emitters.slang's cells of a model's glowing triangles, as OxidANT's parse brings them.
struct ModelEmitters
{
    // A cell of emitters.slang's EmitterCell.
    static constexpr std::uint32_t kCellWords = 4;

    std::vector<std::uint32_t> cells;
    // One per mesh.
    std::vector<MeshEmitters> meshes;
};

}// namespace Kataglyphis
