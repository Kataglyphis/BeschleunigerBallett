#pragma once

#include <algorithm>
#include <glm/glm.hpp>
#include <optional>

#include "renderer/SceneUBO.hpp"

// Plain header, not a module, so the CPU suites can pin when the map rebakes and when the path tracer restarts.
namespace Kataglyphis {

// OxidANT's cloud_shadow.slang CLOUD_SHADOW_MAX_STEPS: the bake's step cap, so march steps above it bake alike.
inline constexpr float kCloudShadowMaxSteps = 16.0F;

// What one cloud-shadow bake reads: the SceneUBO's four packed cloud rows and the way the sun's light travels.
struct CloudShadowKey
{
    glm::vec4 lightMarch{ 0.0F };
    glm::vec4 meshScale{ 0.0F };
    glm::vec4 meshOffset{ 0.0F };
    glm::vec4 parameters{ 0.0F };
    glm::vec3 lightDirection{ 0.0F };

    friend auto operator==(const CloudShadowKey &, const CloudShadowKey &) -> bool = default;
};

// Only what changes the bake: it sets its own light steps, powder lights the march alone, and it caps march steps.
inline auto makeCloudShadowKey(const VulkanRendererInternals::SceneUBO &ubo) -> CloudShadowKey
{
    glm::vec4 parameters = ubo.cloudParameters;
    parameters.z = 0.0F;
    parameters.w = std::min(parameters.w, kCloudShadowMaxSteps);
    return CloudShadowKey{ .lightMarch =
                             glm::vec4(0.0F, ubo.cloudLightMarch.y, ubo.cloudLightMarch.z, ubo.cloudLightMarch.w),
        .meshScale = ubo.cloudMeshScale,
        .meshOffset = ubo.cloudMeshOffset,
        .parameters = parameters,
        .lightDirection = glm::vec3(ubo.dirLight.direction) };
}

// A wind that blows drifts the noise every frame, so the map follows it; nothing else moves it.
inline auto needsCloudShadowBake(const std::optional<CloudShadowKey> &baked, const CloudShadowKey &current) -> bool
{ return !baked.has_value() || *baked != current; }

// The key without the wind's offset (lightMarch.yzw): the path tracer's mean averages the drifting shadow.
inline auto cloudShadowShape(const CloudShadowKey &key) -> CloudShadowKey
{
    CloudShadowKey shape = key;
    shape.lightMarch = glm::vec4(0.0F);
    return shape;
}

// What the map holds: a recorded bake counts once its command buffer is submitted, never for a dropped frame.
struct CloudShadowBakes
{
    std::optional<CloudShadowKey> baked;
    std::optional<CloudShadowKey> recorded;

    [[nodiscard]] auto needed(const CloudShadowKey &key) const -> bool { return needsCloudShadowBake(baked, key); }
    void record(const CloudShadowKey &key) { recorded = key; }
    void submitted()
    {
        if (recorded.has_value()) { baked = recorded; }
        recorded.reset();
    }
    void dropped() { recorded.reset(); }
    void forget() { *this = CloudShadowBakes{}; }
};

}// namespace Kataglyphis
