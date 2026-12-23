#ifndef KATAGLYPHIS_VULKAN_OBJECT_DESCRIPTION_HPP
#define KATAGLYPHIS_VULKAN_OBJECT_DESCRIPTION_HPP

#include <cstdint>

struct ObjectDescription
{
    uint64_t vertex_address;
    uint64_t index_address;
    uint64_t material_index_address;
    uint64_t material_address;
    // First global texture slot of this model (textureIDs are model-local); layout pinned to scene_types.slang.
    uint32_t texture_offset;
    // Nonzero while a pose mirrors the mesh, whose front faces then wind the other way than its indices.
    uint32_t winding_reversed;
};

#endif
