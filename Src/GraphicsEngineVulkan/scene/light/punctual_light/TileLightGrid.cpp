// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "scene/light/punctual_light/TileLightGrid.hpp"

#include <algorithm>
#include <cstddef>

#include <glm/gtc/type_ptr.hpp>

#include "common/host_device_shared_vars.hpp"
#include "oxidant_bridge/light_tiles.h"

namespace Kataglyphis {

namespace {

    namespace ox = kataglyphis::oxidant::light_tiles;

    constexpr std::size_t kRowsPerLight = 4;

}// namespace

struct TileLightGrid::Binner
{ rust::Box<ox::TileLightBinner> state = ox::new_tile_light_binner(); };

glm::mat4 projectionWithClipYUp(const glm::mat4 &vulkanProjection)
{
    glm::mat4 flipped = vulkanProjection;
    // Row 1 of a column-major matrix is the second component of every column.
    for (int column = 0; column < 4; ++column) { flipped[column][1] = -flipped[column][1]; }
    return flipped;
}

TileLightStats tileLightStats(TileLightCounts tiles, std::span<const uint32_t> grid)
{
    TileLightStats stats{ .tilesX = tiles.tilesX, .tilesY = tiles.tilesY };
    for (std::size_t tile = 0; tile + 1 < grid.size(); tile += 2) {
        const uint32_t count = grid[tile];
        if (count == 0U) {
            ++stats.empty;
        } else if (count > static_cast<uint32_t>(MAX_LIGHTS_PER_TILE)) {
            ++stats.overflowing;
        } else {
            ++stats.listing;
            stats.indexWords += count;
        }
    }
    return stats;
}

TileLightGrid::TileLightGrid() : binner(std::make_unique<Binner>()) {}
TileLightGrid::~TileLightGrid() = default;
TileLightGrid::TileLightGrid(TileLightGrid &&) noexcept = default;
TileLightGrid &TileLightGrid::operator=(TileLightGrid &&) noexcept = default;

void TileLightGrid::clear()
{
    counts = {};
    gridWords.clear();
    indexWords.clear();
}

TileLightCounts TileLightGrid::bin(const glm::mat4 &view,
  const glm::mat4 &vulkanProjection,
  uint32_t width,
  uint32_t height,
  std::span<const glm::vec4> lightRows)
{
    clear();
    if (lightRows.empty() || lightRows.size() % kRowsPerLight != 0U) { return counts; }

    ox::BinInput input{};
    std::copy_n(glm::value_ptr(view), input.view.size(), input.view.begin());
    const glm::mat4 projection = projectionWithClipYUp(vulkanProjection);
    std::copy_n(glm::value_ptr(projection), input.projection_y_up.size(), input.projection_y_up.begin());
    input.width = width;
    input.height = height;
    const rust::Slice<const float> rows(glm::value_ptr(lightRows.front()), lightRows.size() * 4U);
    const ox::BinCounts binned = binner->state->bin(input, rows);
    // Refused, or every tile would overflow: zero tiles shade every light.
    if (!binned.ok || binned.tiles_x == 0U || binned.tiles_y == 0U) { return counts; }

    gridWords.resize(binned.grid_words);
    indexWords.resize(binned.index_words);
    if (!binner->state->write_grid(rust::Slice<uint32_t>(gridWords.data(), gridWords.size()),
          rust::Slice<uint32_t>(indexWords.data(), indexWords.size()))) {
        gridWords.clear();
        indexWords.clear();
        return counts;
    }
    counts = TileLightCounts{ binned.tiles_x, binned.tiles_y };
    return counts;
}

}// namespace Kataglyphis
