#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>

#include "common/Fog.hpp"
#include "renderer/SceneUBO.hpp"
#include "scene/atmospheric_effects/clouds/CloudShadowKey.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// One white surface everywhere under a uniform sky and no lights; the defaults are the Rust editor's White furnace.
struct PathTracingFurnace
{
    bool on{ false };
    float radiance{ 1.0F };
    float metallic{ 0.0F };
    float roughness{ 0.5F };

    friend auto operator==(const PathTracingFurnace &, const PathTracingFurnace &) -> bool = default;
};

// The sky a path sees: drawn_sky.slang's mode, and how many computed skies were baked before it.
struct PathTracingSky
{
    float mode{ 1.0F };
    std::uint32_t revision{ 0 };

    friend auto operator==(const PathTracingSky &, const PathTracingSky &) -> bool = default;
};

// Inputs whose change must reset accumulation; the cascades and the clouds' wind stay out, as the tracer ignores them.
struct PathTracingHistoryKey
{
    glm::mat4 view{ 1.0F };
    glm::mat4 projection{ 1.0F };
    // w is the Ambient slider, which scales the sky a bounce that misses sees.
    glm::vec4 lightDirectionAndAmbient{ 0.0F };
    glm::vec4 lightColorAndRadiance{ 0.0F };
    // Every path draws a point of the sun's disk.
    float sunTanRadius{ 0.0F };
    int samplesPerPixel{ 0 };
    int maxBounces{ 0 };
    // The target of samples stays out: a mean may go on past it.
    float clampSample{ 0.0F };
    float lensRadius{ 0.0F };
    // 0 for a pinhole, which has no focus.
    float focusDistance{ 0.0F };
    // The same mean either way, but the switch shows its noise from the first sample, as OxidANT's does.
    bool sampleSky{ true };
    // As sampleSky, for glowing surfaces.
    bool sampleEmitters{ true };
    // A camera miss draws it, and it lights the bounces through the IBL.
    PathTracingSky sky{};
    // Another surface and sky: a mean across the switch would blend the scene into the furnace.
    PathTracingFurnace furnace{};
    // The denoiser needs what each sample saw first from the mean's start.
    bool denoise{ false };
    // What every camera ray passes through.
    FogParams fog{};
    // The clouds' shape and density while they shadow the sun: the wind's drift averages into the mean instead.
    std::optional<CloudShadowKey> cloudShadow{};

    friend auto operator==(const PathTracingHistoryKey &, const PathTracingHistoryKey &) -> bool = default;
};

// dirLight.direction.w is the Ambient slider: a bounce that misses reads it, so it restarts the mean too.
inline auto makePathTracingHistoryKey(const glm::mat4 &view,
  const glm::mat4 &projection,
  const DirectionalLightData &light,
  float sunTanRadius,
  int samplesPerPixel,
  int maxBounces,
  float clampSample,
  float lensRadius,
  float focusDistance,
  bool sampleSky,
  bool sampleEmitters,
  const PathTracingSky &sky,
  const PathTracingFurnace &furnace,
  bool denoise,
  const FogParams &fog,
  const std::optional<CloudShadowKey> &cloudShadow = std::nullopt) -> PathTracingHistoryKey
{
    return PathTracingHistoryKey{
        .view = view,
        .projection = projection,
        .lightDirectionAndAmbient = light.direction,
        .lightColorAndRadiance = light.color,
        .sunTanRadius = sunTanRadius,
        .samplesPerPixel = samplesPerPixel,
        .maxBounces = maxBounces,
        .clampSample = clampSample,
        .lensRadius = lensRadius,
        .focusDistance = lensRadius > 0.0F ? focusDistance : 0.0F,
        .sampleSky = sampleSky,
        .sampleEmitters = sampleEmitters,
        .sky = sky,
        .furnace = furnace,
        .denoise = denoise,
        .fog = fog,
        .cloudShadow = cloudShadow,
    };
}

// Whether `now` sees the same scene under the same light as `last`, from wherever: then the denoiser keeps what it found.
inline auto onlyTheCameraMoved(const PathTracingHistoryKey &last, PathTracingHistoryKey now) -> bool
{
    if (!sameAir(last.fog, now.fog)) { return false; }
    now.view = last.view;
    now.projection = last.projection;
    now.fog = last.fog;
    return now == last;
}

}// namespace Kataglyphis::VulkanRendererInternals
