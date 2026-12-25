#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "renderer/SceneUBO.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// A name, because the API docs' parser ends a signature at the first parenthesis, which sizeof brings into a return type.
using SceneUniformBytes = std::array<std::byte, sizeof(SceneUBO)>;

// What a frame draws, camera and size aside: while none of it changes, a still picture's mean is taken without a clip.
struct TemporalScene
{
    // The lights, the shadows, the clouds with their wind, the sky's light and SSAO's strength.
    SceneUniformBytes uniforms{};
    // drawnRenderMode()'s value and the raster path.
    int renderMode{ 0 };
    int rasterPath{ 0 };
    // The forward pass's, whose edges a switch moves.
    std::uint32_t samples{ 1 };
    float ssaoRadius{ 0.0F };
    bool clouds{ false };
    bool cloudsAtHalfResolution{ false };
    // A SkyUniforms.hpp mode, and how many computed skies were baked before it.
    float skyMode{ 0.0F };
    std::uint32_t skyRevision{ 0 };
    // The debug lines' switches, of which one holds the culling view.
    std::uint8_t debugLines{ 0 };
    // Whether far meshes are drawn with fewer triangles.
    bool levels{ false };
    // Counts what changes in place: another model, a pose, a transform, a skybox.
    std::uint64_t changes{ 0 };

    friend auto operator==(const TemporalScene &, const TemporalScene &) -> bool = default;
};

inline auto sceneUniformBytes(const SceneUBO &scene) -> SceneUniformBytes
{
    SceneUniformBytes bytes{};
    std::memcpy(bytes.data(), &scene, bytes.size());
    return bytes;
}

}// namespace Kataglyphis::VulkanRendererInternals
