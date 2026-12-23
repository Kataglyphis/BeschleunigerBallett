// Host mirror of OxidANT's sky.slang SkyUniforms; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once

#include <glm/glm.hpp>

#include "common/Fog.hpp"
#include "common/HostDeviceGlmAliases.hpp"

namespace Kataglyphis {

// drawn_sky.slang's modes; 0, a procedural sky, is Rust's: here mode 1's cube map without faces is AnalyticSky.hpp's.
inline constexpr float kSkyModeCubeMap = 1.0F;
inline constexpr float kSkyModeSwitchedOff = 2.0F;
inline constexpr float kSkyModeComputed = 3.0F;

// The sky the editor's switch and its Sky row ask for.
constexpr auto pickedSkyMode(bool skyboxEnabled, bool atmosphereEnabled) -> float
{
    if (!skyboxEnabled) { return kSkyModeSwitchedOff; }
    return atmosphereEnabled ? kSkyModeComputed : kSkyModeCubeMap;
}

struct SkyUniforms
{
    mat4 inv_view_proj;
    // xyz: towards the light, w: its intensity.
    vec4 light_dir_intensity;
    // x: the mode, y: the photo's yaw about up.
    vec4 mode;
    // The computed sky's sun: its light on the scene, w: the tangent of its angular radius.
    vec4 sun_disk;
    FogParams fog;
};

// light is SceneUBO's sun: its colour and in w its intensity, which the computed sky's air has dimmed.
inline auto makeSkyUniforms(const glm::mat4 &projection,
  const glm::mat4 &view,
  glm::vec3 lightTravelDirection,
  glm::vec4 light,
  float sunTanRadius,
  float skyMode,
  float skyYaw,
  const FogParams &fog) -> SkyUniforms
{
    SkyUniforms uniforms{};
    uniforms.inv_view_proj = glm::inverse(projection * view);
    uniforms.light_dir_intensity = glm::vec4(-lightTravelDirection, light.w);
    uniforms.mode = glm::vec4(skyMode, skyYaw, 0.0F, 0.0F);
    uniforms.sun_disk = glm::vec4(glm::vec3(light) * light.w, sunTanRadius);
    uniforms.fog = fog;
    return uniforms;
}

}// namespace Kataglyphis
