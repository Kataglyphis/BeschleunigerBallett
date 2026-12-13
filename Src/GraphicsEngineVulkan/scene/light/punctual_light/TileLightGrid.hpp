#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>

namespace Kataglyphis {

// What one bin built: tiles across and down, 0 when every fragment shades every light.
struct TileLightCounts
{
    uint32_t tilesX = 0;
    uint32_t tilesY = 0;
};

// Test instrumentation over one grid: how many tiles list lights, list none, or overflow and shade every light.
struct TileLightStats
{
    uint32_t tilesX = 0;
    uint32_t tilesY = 0;
    uint32_t listing = 0;
    uint32_t empty = 0;
    uint32_t overflowing = 0;
    uint32_t indexWords = 0;
};

// The Vulkan projection with clip y up, the convention OxidANT's binner and Rust's projection share.
[[nodiscard]] glm::mat4 projectionWithClipYUp(const glm::mat4 &vulkanProjection);

// Counts `grid`'s [count, offset] tiles; `tiles` is the grid's shape.
[[nodiscard]] TileLightStats tileLightStats(TileLightCounts tiles, std::span<const uint32_t> grid);

// OxidANT's tile binning (render_core::tile_grid) through the bridge, with the grid copied into vectors kept warm.
class TileLightGrid
{
  public:
    TileLightGrid();
    ~TileLightGrid();
    TileLightGrid(const TileLightGrid &) = delete;
    TileLightGrid &operator=(const TileLightGrid &) = delete;
    TileLightGrid(TileLightGrid &&) noexcept;
    TileLightGrid &operator=(TileLightGrid &&) noexcept;

    // Bins `lightRows`, four rows per light without the count row, over a `width` x `height` target. Zero tiles,
    // and empty spans, when there is no light or the bridge refused.
    TileLightCounts bin(const glm::mat4 &view,
      const glm::mat4 &vulkanProjection,
      uint32_t width,
      uint32_t height,
      std::span<const glm::vec4> lightRows);

    // Forgets the last bin, as a frame that shades every light without binning.
    void clear();

    // The last bin's [count, offset] per tile and the index list behind it; the shader's buffers take them as they are.
    [[nodiscard]] std::span<const uint32_t> grid() const { return gridWords; }
    [[nodiscard]] std::span<const uint32_t> indices() const { return indexWords; }
    [[nodiscard]] TileLightStats stats() const { return tileLightStats(counts, gridWords); }

  private:
    struct Binner;
    std::unique_ptr<Binner> binner;
    TileLightCounts counts{};
    std::vector<uint32_t> gridWords;
    std::vector<uint32_t> indexWords;
};

}// namespace Kataglyphis
