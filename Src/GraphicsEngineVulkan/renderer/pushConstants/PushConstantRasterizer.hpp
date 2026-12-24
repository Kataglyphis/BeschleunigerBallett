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
};

}// namespace Kataglyphis::VulkanRendererInternals
