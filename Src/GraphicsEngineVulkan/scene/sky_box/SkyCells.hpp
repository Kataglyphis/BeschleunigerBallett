#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

namespace Kataglyphis {

// sky_table.slang's cells a side of a cube face, OxidANT's SKY_TABLE_EDGE; SkyCellsUnit holds the bridge to it.
// Four floats a cell, the faces below each other.
inline constexpr std::uint32_t kSkyCellsEdge = 64;
inline constexpr std::uint32_t kSkyCellsHeight = 6 * kSkyCellsEdge;
inline constexpr std::size_t kSkyCellsFloats = std::size_t{ 4 } * kSkyCellsEdge * kSkyCellsHeight;

// The sky the cells were made of.
struct SkyCellsSource
{
    // The computed sky, else the photo.
    bool computed = false;
    // Which computed sky: ComputedSky::revision().
    std::uint32_t revision = 0;
    // The radiance that joins the photo below the horizon.
    glm::vec3 ground{ 0.0F };

    friend auto operator==(const SkyCellsSource &, const SkyCellsSource &) -> bool = default;
};

// The cells the path tracer draws the sky by, made for a frame that draws from them and kept until its sky is another.
class SkyCells
{
  public:
    // This frame draws from this sky. make runs for another sky only and gives kSkyCellsFloats floats or none.
    template<typename Make> void follow(const SkyCellsSource &sky, Make &&make)
    {
        drawn = true;
        if (source == sky) { return; }
        source = sky;
        texels = std::forward<Make>(make)();
        if (texels.size() != kSkyCellsFloats) { texels.clear(); }
        pending = !texels.empty();
    }
    // This frame draws nothing from the sky.
    void rest() { drawn = false; }

    // What the shader takes for the cells a side; 0 for a frame without cells.
    [[nodiscard]] std::uint32_t edge() const { return drawn && !texels.empty() ? kSkyCellsEdge : 0U; }
    // Row by row, the faces below each other.
    [[nodiscard]] std::span<const float> cells() const { return texels; }
    // The frame draws from cells that no submitted frame uploaded.
    [[nodiscard]] bool uploadDue() const { return pending && edge() > 0U; }
    // The frame was submitted, with the upload if one was due.
    void frameSubmitted() { pending = pending && !uploadDue(); }

  private:
    std::optional<SkyCellsSource> source{};
    std::vector<float> texels{};
    bool drawn{ false };
    bool pending{ false };
};

}// namespace Kataglyphis
