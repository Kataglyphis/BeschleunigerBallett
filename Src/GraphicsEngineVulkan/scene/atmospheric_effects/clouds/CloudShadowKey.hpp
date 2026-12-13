#pragma once

#include <glm/glm.hpp>
#include <optional>

#include "renderer/SceneUBO.hpp"

// Plain header, not a module, so the CPU suites can pin when the map rebakes and when the path tracer restarts.
namespace Kataglyphis {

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

inline auto makeCloudShadowKey(const VulkanRendererInternals::SceneUBO &ubo) -> CloudShadowKey
{
    return CloudShadowKey{ .lightMarch = ubo.cloudLightMarch,
        .meshScale = ubo.cloudMeshScale,
        .meshOffset = ubo.cloudMeshOffset,
        .parameters = ubo.cloudParameters,
        .lightDirection = glm::vec3(ubo.dirLight.direction) };
}

// A wind that blows drifts the noise every frame, so the map follows it; nothing else moves it.
inline auto needsCloudShadowBake(const std::optional<CloudShadowKey> &baked, const CloudShadowKey &current) -> bool
{ return !baked.has_value() || *baked != current; }

// The key without the wind's offset (lightMarch.yzw): the path tracer's mean averages the drifting shadow.
inline auto cloudShadowShape(const CloudShadowKey &key) -> CloudShadowKey
{
    CloudShadowKey shape = key;
    shape.lightMarch = glm::vec4(key.lightMarch.x, 0.0F, 0.0F, 0.0F);
    return shape;
}

}// namespace Kataglyphis
