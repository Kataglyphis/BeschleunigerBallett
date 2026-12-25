// Host mirror of the raster push constants; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include <cstdint>

#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

// Push constant structure for the raster
struct PushConstantRasterizer
{
    // The vertex stage derives the normal transform from it (gltf_material.slang's normal_transform).
    mat4 model;
    // This draw's object_description entry.
    uint objectIndex;
    // Whether the mesh is drawn at the places of `instances`, the device address of the draw's first one.
    uint instanced = 0;
    uint64_t instances = 0;
    // The address of CullUniforms.hpp's CulledDraw records, which an indirect call's draws read instead of the above.
    uint64_t draws = 0;
    // Where the draw's triangles start in its mesh's material ids: a level of detail's lie behind the whole mesh's.
    uint firstTriangle = 0;
};

}// namespace Kataglyphis::VulkanRendererInternals
