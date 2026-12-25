#pragma once

#include <glm/glm.hpp>

#include "common/HostDeviceGlmAliases.hpp"

namespace Kataglyphis {

// fog.slang's FogParams, the end of SceneUBO and SkyUniforms; SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
struct FogParams
{
    // w: how deep into the view the volume goes, 0 while nothing shadows the fog and no pass reads the volume.
    vec4 air;
    vec4 sky;
    vec4 eye;
    vec4 axis;
    vec4 corner;
    vec4 across;
    vec4 down;
    vec4 to_sun;
    vec4 sun;
    vec4 far_takes;
    vec4 far_molecules;
    vec4 far_haze;
    vec4 far_glow;

    friend auto operator==(const FogParams &, const FogParams &) -> bool = default;
};

// The computed sky's air between the scene and the eye, as OxidANT's render_core::atmosphere gives it; none by default.
struct FarAir
{
    // The optical depth of a way as long as the scene is large.
    glm::vec3 takes{ 0.0F };
    // The sun's light that endless such air sends to the eye, over each kind's phase function.
    glm::vec3 molecules{ 0.0F };
    glm::vec3 haze{ 0.0F };
    // The light it scattered more than once.
    glm::vec3 glow{ 0.0F };
};

// The FOG section and what a frame sees its fog with, as OxidANT's render_core::fog takes them.
struct FogView
{
    bool enabled{ false };
    float density{ 0.0F };
    float height{ 0.0F };
    float glow{ 0.0F };
    // The scene's world box, whose bottom is the fog's base; an inverted one when the scene is empty.
    glm::vec3 boxMin{ 1.0F };
    glm::vec3 boxMax{ -1.0F };
    glm::vec3 eye{ 0.0F };
    glm::mat4 view{ 1.0F };
    // Without temporal anti-aliasing's jitter, or the volume wavers and the mean of a still picture never holds.
    glm::mat4 projection{ 1.0F };
    // How deep into the view something may shadow the sun; 0 when nothing does.
    float reach{ 0.0F };
    // The share of the sun's light a shadow takes away.
    float shade{ 1.0F };
    // The sky's mean radiance over its upper and its lower hemisphere.
    glm::vec3 skyTop{ 0.0F };
    glm::vec3 skyBottom{ 0.0F };
    // Of any length.
    glm::vec3 towardsSun{ 0.0F, 1.0F, 0.0F };
    // Its colour times its radiance, where it meets the scene.
    glm::vec3 sun{ 0.0F };
    // There with or without fog.
    FarAir farAir{};
};

// What the shaders draw the frame's fog from, the settings clamped to the editor's ranges (FrameMath.cpp).
auto fogParams(const FogView &view) -> FogParams;

// Whether two frames' fogs differ at most by the camera that sees them (FrameMath.cpp).
auto sameAir(const FogParams &last, const FogParams &now) -> bool;

}// namespace Kataglyphis
