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
    // The computed sky's air before a distant scene; all 0 without any.
    vec4 far_takes;
    vec4 far_molecules;
    vec4 far_haze;
    vec4 far_glow;

    friend auto operator==(const FogParams &, const FogParams &) -> bool = default;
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
};

// What the shaders draw the frame's fog from, the settings clamped to the editor's ranges (FrameMath.cpp).
auto fogParams(const FogView &view) -> FogParams;

}// namespace Kataglyphis
