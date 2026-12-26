module;
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <span>
#include <vector>

#include "common/LightDirection.hpp"
#include "renderer/pushConstants/PushConstantShadow.hpp"
#include "scene/light/directional_light/CascadeFitBridge.hpp"

module kataglyphis.vulkan.cascaded_shadow_map;

// Own TU of the module, so pure-math callers (perfSuite) never link Scene; the fit is OxidANT's, via CascadeFitBridge.

namespace Kataglyphis {

uint32_t clampCascadeCount(uint32_t requested, uint32_t maxCascades, uint32_t deviceViewLimit)
{
    uint32_t const clamped = std::min({ requested, maxCascades, deviceViewLimit });
    return std::max<uint32_t>(1U, clamped);
}

ShadowPushConstants makeShadowPush(const glm::mat4 &modelMatrix, uint32_t cascadeIndex, uint64_t instances)
{
    // Trivial but named, so a unit test pins that the caller's model matrix, not identity, reaches the GPU.
    return ShadowPushConstants{ modelMatrix, cascadeIndex, instances != 0 ? 1U : 0U, instances };
}

ShadowSetBinding shadowSetBinding(bool hasSharedSet)
{
    // Without the shared set, firstSet = 1 keeps the light matrices at the layout's set 1, not 0.
    if (hasSharedSet) { return ShadowSetBinding{ 0, 2 }; }
    return ShadowSetBinding{ 1, 1 };
}

std::vector<CascadeData> computeCascadeData(uint32_t numCascades, const CascadeFitParams &params)
{
    // Allocating wrapper for callers off the frame path; the maths lives in computeCascadeDataInto.
    std::vector<CascadeData> cascadeData(numCascades);
    computeCascadeDataInto(cascadeData, numCascades, params);
    return cascadeData;
}

void computeCascadeDataInto(std::span<CascadeData> out, uint32_t numCascades, const CascadeFitParams &params)
{
    if (numCascades == 0U) { return; }
    // Refuse rather than clamp: an under-sized buffer would get a silently truncated cascade set.
    if (out.size() < numCascades) { return; }

    // The engine's lightDir is the way the light travels; the fit takes the way toward the light.
    const CascadeFitRequest request{
        .view = params.cameraView,
        .fovYDeg = params.cameraFov,
        .aspect = params.aspect,
        .nearPlane = params.nearPlane,
        .farPlane = params.farPlane,
        .towardLight = -normalizedLightDirection(params.lightDir),
        .shadowDistance = params.shadowDistance,
        .splitLambda = params.splitLambda,
        .resolution = params.shadowMapResolution,
        .cascadeCount = numCascades,
        .hasBounds = params.hasSceneBounds,
        .boundsMin = params.sceneMin,
        .boundsMax = params.sceneMax,
    };

    // Room for the largest fit the shader reads, on the stack: the frame path allocates nothing.
    std::array<float, kCascadeFitCapacity * kCascadeFitFloatsPerCascade> fitted{};
    // Cannot refuse once clampCascadeCount has bounded numCascades; a refusal leaves out as it was.
    if (!fitCascadesInRust(request, fitted)) { return; }

    for (uint32_t i = 0; i < numCascades; i++) {
        const float *slot = fitted.data() + (static_cast<std::size_t>(i) * kCascadeFitFloatsPerCascade);
        out[i].viewProjMatrix = glm::make_mat4(slot);
        out[i].splitDepth = slot[16];
        out[i].biasScale = slot[17];
    }
}

}// namespace Kataglyphis
