// Host mirror of rasterizer/shadows/shadow_map.slang's push constants; SharedStructOffsetsMatchTheCompiledSpirv pins it.
#pragma once
#include <cstdint>
#include <glm/glm.hpp>
namespace Kataglyphis {

struct ShadowPushConstants
{
    glm::mat4 model;
    uint32_t cascadeIndex;
    // PushConstantRasterizer's pair of the same names.
    uint32_t instanced = 0;
    uint64_t instances = 0;
};

}// namespace Kataglyphis
