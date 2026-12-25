#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "common/Fog.hpp"
#include "scene/sky_box/CloudAmbient.hpp"

namespace Kataglyphis {

// sky_view.slang's SKY_VIEW_SIZE, four floats a texel; SkyBakerUnit holds the bridge to it.
inline constexpr std::uint32_t kSkyTableWidth = 64;
inline constexpr std::uint32_t kSkyTableHeight = 96;
inline constexpr std::size_t kSkyTableFloats = std::size_t{ 4 } * kSkyTableWidth * kSkyTableHeight;

// What the computed sky depends on.
struct SkyInputs
{
    float haze = 0.0F;
    // Of any length.
    glm::vec3 towardsSun{ 0.0F, 1.0F, 0.0F };
    // The sun's colour times its radiance, over the air.
    glm::vec3 light{ 0.0F };
};

// OxidANT's computed sky (render_core::atmosphere) through the bridge, its tables kept between frames.
class SkyBaker
{
  public:
    SkyBaker();
    ~SkyBaker();
    SkyBaker(const SkyBaker &) = delete;
    SkyBaker &operator=(const SkyBaker &) = delete;
    SkyBaker(SkyBaker &&) noexcept;
    SkyBaker &operator=(SkyBaker &&) noexcept;

    // Bakes what inputs changed, everything the first time; whether the sky is another one now.
    bool follow(const SkyInputs &inputs);

    // The sun's light where it meets the scene, black once it has set.
    [[nodiscard]] glm::vec3 sunlight() const;
    // The sky's means over and under the horizon, which light the clouds.
    [[nodiscard]] CloudAmbient ambient() const;
    // The air before a scene whose size stands for this many kilometres; none for 0.
    [[nodiscard]] FarAir farAir(float distance) const;
    // The table as sky_view.slang reads it, kSkyTableFloats row by row; empty before the first follow().
    [[nodiscard]] std::span<const float> texels() const;
    // sky_table.slang's cells for the baked sky with its sun towards +X, kSkyCellsFloats of them; empty before the first
    // follow() and for a sky without a bright part.
    [[nodiscard]] std::vector<float> skyCells() const;
    // The baked sky towards dir as the shaders read it, without the sun's disk; the goldens compare frames with it.
    [[nodiscard]] glm::vec3 radiance(glm::vec3 dir, glm::vec3 towardsSun) const;

  private:
    struct Baker;
    std::unique_ptr<Baker> baker;
};

}// namespace Kataglyphis
