// CPU tests for the tile-light grid the raster lighting reads: OxidANT's binner behind the bridge, fed the engine's
// Vulkan matrices; no device.

#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstdint>
#include <random>
#include <span>
#include <utility>
#include <vector>

#include "common/SceneUboMarshal.hpp"
#include "common/host_device_shared_vars.hpp"
#include "scene/light/punctual_light/TileLightGrid.hpp"

namespace {

using Kataglyphis::makeViewportRemap;
using Kataglyphis::makeVulkanProjection;
using Kataglyphis::projectionWithClipYUp;
using Kataglyphis::TileLightCounts;
using Kataglyphis::TileLightGrid;
using Kataglyphis::tileLightStats;
using Kataglyphis::ViewportFraction;

constexpr uint32_t kWidth = 256;
constexpr uint32_t kHeight = 192;
constexpr auto kTile = static_cast<uint32_t>(LIGHT_TILE_SIZE);
constexpr auto kMaxPerTile = static_cast<uint32_t>(MAX_LIGHTS_PER_TILE);

void appendPointLight(std::vector<glm::vec4> &rows, glm::vec3 position, float range)
{
    rows.emplace_back(position, 1.0F);
    rows.emplace_back(1.0F, 1.0F, 1.0F, range);
    rows.emplace_back(0.0F, 0.0F, -1.0F, 1.0F);
    rows.emplace_back(1.0F, 0.0F, 0.0F, 0.0F);
}

glm::mat4 frontView() { return glm::lookAt(glm::vec3(0.0F, 0.0F, 5.0F), glm::vec3(0.0F), glm::vec3(0.0F, 1.0F, 0.0F)); }

glm::mat4 projection(uint32_t width, uint32_t height)
{ return makeVulkanProjection(45.0F, static_cast<float>(width) / static_cast<float>(height), 0.1F, 100.0F); }

// Whether a fragment in tile (tx, ty) shades `light`: the tile lists it, or overflows and shades every light.
bool tileShades(const TileLightGrid &grid, TileLightCounts tiles, uint32_t tx, uint32_t ty, uint32_t light)
{
    const std::size_t entry = 2U * (static_cast<std::size_t>(ty) * tiles.tilesX + tx);
    const uint32_t count = grid.grid()[entry];
    if (count > kMaxPerTile) { return true; }
    const std::span<const uint32_t> listed = grid.indices().subspan(grid.grid()[entry + 1], count);
    return std::ranges::any_of(listed, [light](uint32_t index) { return index == light; });
}

// The tile rows and columns whose fragments shade light 0.
struct Covered
{
    uint32_t minX = UINT32_MAX;
    uint32_t minY = UINT32_MAX;
    uint32_t maxX = 0;
    uint32_t maxY = 0;
    uint32_t tiles = 0;
};

Covered coveredBy(const TileLightGrid &grid, TileLightCounts tiles)
{
    Covered covered;
    for (uint32_t ty = 0; ty < tiles.tilesY; ++ty) {
        for (uint32_t tx = 0; tx < tiles.tilesX; ++tx) {
            if (!tileShades(grid, tiles, tx, ty, 0U)) { continue; }
            covered.minX = std::min(covered.minX, tx);
            covered.minY = std::min(covered.minY, ty);
            covered.maxX = std::max(covered.maxX, tx);
            covered.maxY = std::max(covered.maxY, ty);
            ++covered.tiles;
        }
    }
    return covered;
}

TEST(TileLightGridUnit, ClipYUpNegatesOnlyTheProjectedY)
{
    const glm::mat4 vulkan = projection(kWidth, kHeight);
    const glm::mat4 flipped = projectionWithClipYUp(vulkan);
    for (const glm::vec4 point : { glm::vec4(0.3F, -1.2F, -4.0F, 1.0F), glm::vec4(-2.0F, 0.7F, -9.5F, 1.0F) }) {
        const glm::vec4 a = vulkan * point;
        const glm::vec4 b = flipped * point;
        EXPECT_FLOAT_EQ(b.x, a.x);
        EXPECT_FLOAT_EQ(b.y, -a.y);
        EXPECT_FLOAT_EQ(b.z, a.z);
        EXPECT_FLOAT_EQ(b.w, a.w);
    }
}

TEST(TileLightGridUnit, TheGridCoversTheTargetInWholeTiles)
{
    std::vector<glm::vec4> rows;
    appendPointLight(rows, glm::vec3(0.0F), 0.5F);
    TileLightGrid grid;
    const TileLightCounts tiles = grid.bin(frontView(), projection(250, 190), 250, 190, rows);
    EXPECT_EQ(tiles.tilesX, (250U + kTile - 1U) / kTile);
    EXPECT_EQ(tiles.tilesY, (190U + kTile - 1U) / kTile);
    EXPECT_EQ(grid.grid().size(), 2U * tiles.tilesX * tiles.tilesY);
}

// The Vulkan projection draws world up at the top of the image: a binner that kept clip y down would list it below.
TEST(TileLightGridUnit, ALightAboveTheCentreListsInTheTopRowsOnly)
{
    const glm::mat4 vulkan = projection(kWidth, kHeight);
    TileLightGrid grid;
    const uint32_t middleRow = kHeight / kTile / 2U;
    const uint32_t middleColumn = kWidth / kTile / 2U;

    std::vector<glm::vec4> above;
    appendPointLight(above, glm::vec3(0.0F, 1.2F, 0.0F), 0.3F);
    const TileLightCounts aboveTiles = grid.bin(frontView(), vulkan, kWidth, kHeight, above);
    const Covered top = coveredBy(grid, aboveTiles);
    ASSERT_GT(top.tiles, 0U);
    EXPECT_LT(top.maxY, middleRow);

    std::vector<glm::vec4> right;
    appendPointLight(right, glm::vec3(1.5F, 0.0F, 0.0F), 0.3F);
    const Covered side = coveredBy(grid, grid.bin(frontView(), vulkan, kWidth, kHeight, right));
    ASSERT_GT(side.tiles, 0U);
    EXPECT_GE(side.minX, middleColumn);
}

// The docked editor centres the camera in the free rect, so a light at the view's centre lists under that rect's centre.
TEST(TileLightGridUnit, ADockedViewportMovesTheLightWithItsRect)
{
    const ViewportFraction rect{ .x0 = 0.4F, .y0 = 0.0F, .x1 = 1.0F, .y1 = 0.5F };
    const glm::mat4 docked = makeViewportRemap(rect) * projection(kWidth, kHeight);
    std::vector<glm::vec4> rows;
    appendPointLight(rows, glm::vec3(0.0F), 0.1F);
    TileLightGrid grid;
    const TileLightCounts tiles = grid.bin(frontView(), docked, kWidth, kHeight, rows);
    const Covered covered = coveredBy(grid, tiles);
    ASSERT_GT(covered.tiles, 0U);
    const auto centreX = static_cast<uint32_t>(0.5F * (rect.x0 + rect.x1) * static_cast<float>(kWidth)) / kTile;
    const auto centreY = static_cast<uint32_t>(0.5F * (rect.y0 + rect.y1) * static_cast<float>(kHeight)) / kTile;
    EXPECT_LE(covered.minX, centreX);
    EXPECT_GE(covered.maxX, centreX);
    EXPECT_LE(covered.minY, centreY);
    EXPECT_GE(covered.maxY, centreY);
    EXPECT_LT(covered.maxY, kHeight / kTile / 2U);
}

// The rule the tiled lighting must keep: every visible point a light reaches lies in a tile that shades it.
TEST(TileLightGridUnit, EveryPixelALightReachesIsInATileThatShadesIt)
{
    std::mt19937 random(1313U);
    std::uniform_real_distribution<float> unit(-1.0F, 1.0F);
    std::uniform_real_distribution<float> rangeOf(0.2F, 2.0F);
    std::uniform_real_distribution<float> fraction(0.0F, 1.0F);
    TileLightGrid grid;
    for (int camera = 0; camera < 6; ++camera) {
        const glm::vec3 eye = glm::normalize(glm::vec3(unit(random), 0.3F + fraction(random), unit(random)))
                              * (6.0F + 6.0F * fraction(random));
        const glm::mat4 view = glm::lookAt(eye, glm::vec3(0.0F), glm::vec3(0.0F, 1.0F, 0.0F));
        const ViewportFraction rect = camera % 2 == 0 ? ViewportFraction{} : ViewportFraction{ 0.3F, 0.1F, 1.0F, 1.0F };
        const glm::mat4 vulkan = makeViewportRemap(rect) * projection(kWidth, kHeight);

        std::vector<glm::vec4> rows;
        std::vector<std::pair<glm::vec3, float>> lights;
        for (int light = 0; light < 60; ++light) {
            const glm::vec3 position(4.0F * unit(random), 4.0F * unit(random), 4.0F * unit(random));
            const float range = rangeOf(random);
            appendPointLight(rows, position, range);
            lights.emplace_back(position, range);
        }
        const TileLightCounts tiles = grid.bin(view, vulkan, kWidth, kHeight, rows);
        ASSERT_EQ(tiles.tilesX, kWidth / kTile) << "camera " << camera;

        uint32_t checked = 0;
        for (uint32_t light = 0; light < lights.size(); ++light) {
            for (int sample = 0; sample < 64; ++sample) {
                const glm::vec3 offset(unit(random), unit(random), unit(random));
                if (glm::length(offset) > 1.0F) { continue; }
                const glm::vec4 clip =
                  vulkan * view * glm::vec4(lights[light].first + offset * lights[light].second, 1.0F);
                if (clip.w <= 0.1F || clip.z < 0.0F || clip.z > clip.w) { continue; }
                const float px = (clip.x / clip.w * 0.5F + 0.5F) * static_cast<float>(kWidth);
                const float py = (clip.y / clip.w * 0.5F + 0.5F) * static_cast<float>(kHeight);
                if (px < 0.0F || py < 0.0F || px >= static_cast<float>(kWidth) || py >= static_cast<float>(kHeight)) {
                    continue;
                }
                const auto tx = static_cast<uint32_t>(px) / kTile;
                const auto ty = static_cast<uint32_t>(py) / kTile;
                EXPECT_TRUE(tileShades(grid, tiles, tx, ty, light))
                  << "camera " << camera << " light " << light << " pixel " << px << "," << py;
                ++checked;
            }
        }
        EXPECT_GT(checked, 500U) << "camera " << camera;
    }
}

TEST(TileLightGridUnit, ALightWithoutARangeListsInEveryTile)
{
    std::vector<glm::vec4> rows;
    appendPointLight(rows, glm::vec3(0.0F, 0.0F, -40.0F), 0.0F);
    TileLightGrid grid;
    const TileLightCounts tiles = grid.bin(frontView(), projection(kWidth, kHeight), kWidth, kHeight, rows);
    EXPECT_EQ(coveredBy(grid, tiles).tiles, tiles.tilesX * tiles.tilesY);
}

TEST(TileLightGridUnit, ALightBehindTheEyeListsNowhere)
{
    std::vector<glm::vec4> rows;
    appendPointLight(rows, glm::vec3(0.0F, 0.0F, 10.0F), 1.0F);
    TileLightGrid grid;
    const TileLightCounts tiles = grid.bin(frontView(), projection(kWidth, kHeight), kWidth, kHeight, rows);
    ASSERT_GT(tiles.tilesX, 0U);
    EXPECT_EQ(grid.stats().empty, tiles.tilesX * tiles.tilesY);
}

// Zero tiles tell the shader to loop over every light, so each refusal still lights the scene in full.
TEST(TileLightGridUnit, RefusedInputGivesZeroTilesAndEmptyBuffers)
{
    const glm::mat4 vulkan = projection(kWidth, kHeight);
    TileLightGrid grid;
    std::vector<glm::vec4> one;
    appendPointLight(one, glm::vec3(0.0F), 1.0F);
    ASSERT_GT(grid.bin(frontView(), vulkan, kWidth, kHeight, one).tilesX, 0U);

    const auto expectRefused = [&grid](TileLightCounts tiles, const char *what) {
        EXPECT_EQ(tiles.tilesX, 0U) << what;
        EXPECT_EQ(tiles.tilesY, 0U) << what;
        EXPECT_TRUE(grid.grid().empty()) << what;
        EXPECT_TRUE(grid.indices().empty()) << what;
    };
    expectRefused(grid.bin(frontView(), vulkan, kWidth, kHeight, {}), "no light");
    expectRefused(grid.bin(frontView(), vulkan, kWidth, kHeight, std::span(one).first(3)), "a partial light");
    expectRefused(grid.bin(frontView(), vulkan, 0, kHeight, one), "a zero-wide target");

    std::vector<glm::vec4> tooMany;
    for (int light = 0; light <= MAX_PUNCTUAL_LIGHTS; ++light) { appendPointLight(tooMany, glm::vec3(0.0F), 1.0F); }
    expectRefused(grid.bin(frontView(), vulkan, kWidth, kHeight, tooMany), "past MAX_PUNCTUAL_LIGHTS");

    std::vector<glm::vec4> wholeScreen;
    for (uint32_t light = 0; light <= kMaxPerTile; ++light) { appendPointLight(wholeScreen, glm::vec3(0.0F), 0.0F); }
    expectRefused(grid.bin(frontView(), vulkan, kWidth, kHeight, wholeScreen), "every tile overflowing");

    grid.bin(frontView(), vulkan, kWidth, kHeight, one);
    grid.clear();
    expectRefused(TileLightCounts{ grid.stats().tilesX, grid.stats().tilesY }, "cleared");
}

TEST(TileLightGridUnit, StatsSortTilesByTheirCount)
{
    const std::vector<uint32_t> words{ 0U, 0U, 3U, 0U, kMaxPerTile + 1U, 3U, kMaxPerTile, 3U };
    const auto stats = tileLightStats(TileLightCounts{ 2U, 2U }, words);
    EXPECT_EQ(stats.empty, 1U);
    EXPECT_EQ(stats.overflowing, 1U);
    EXPECT_EQ(stats.listing, 2U);
    EXPECT_EQ(stats.indexWords, 3U + kMaxPerTile);
}

}// namespace
