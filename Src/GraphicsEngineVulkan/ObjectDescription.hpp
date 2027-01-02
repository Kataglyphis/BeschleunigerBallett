#ifndef KATAGLYPHIS_VULKAN_OBJECT_DESCRIPTION_HPP
#define KATAGLYPHIS_VULKAN_OBJECT_DESCRIPTION_HPP

#include <cstdint>

// How a mesh's front faces wind against its indices; the values are the bridge's PartPose::winding.
enum class MeshWinding : uint32_t {
    Kept = 0,
    // The pose mirrors the whole mesh.
    Reversed = 1,
    // The pose mirrors some of its joints, so only the normals tell a triangle's side.
    Unsure = 2,
};

struct ObjectDescription
{
    uint64_t vertex_address;
    uint64_t index_address;
    uint64_t material_index_address;
    uint64_t material_address;
    // First global texture slot of this model (textureIDs are model-local); layout pinned to scene_types.slang.
    uint32_t texture_offset;
    // A MeshWinding.
    uint32_t winding;
    // 1 where glTF's doubleSided shows the back faces too, else 0.
    uint32_t double_sided;
    // 1 where more than one TLAS instance shows the mesh, else 0.
    uint32_t many_places;
    // The model's highest textureID that the texture arrays hold.
    uint32_t last_texture;
    uint32_t pad0;
};

#endif
