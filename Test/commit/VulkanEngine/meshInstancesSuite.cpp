// A shared mesh's places: the mirrored ones last, drawn in runs of visible ones that wind alike.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "scene/MeshInstances.hpp"

namespace {

using Kataglyphis::forEachVisibleRun;
using Kataglyphis::MeshInstances;
using Kataglyphis::mirrorsWinding;
using Kataglyphis::sortByWinding;
using Runs = std::vector<std::pair<std::size_t, std::size_t>>;

// `seen` has one entry per place.
Runs visibleRuns(const std::vector<bool> &seen, std::size_t kept)
{
    Runs runs;
    forEachVisibleRun(
      seen.size(),
      kept,
      [&](std::size_t place) { return seen[place] ? std::optional<std::uint32_t>(0U) : std::nullopt; },
      [&](std::size_t first, std::size_t count, std::uint32_t /*level*/) { runs.emplace_back(first, count); });
    return runs;
}

glm::mat4 placeAt(float x, const glm::vec3 &scale)
{ return glm::scale(glm::translate(glm::mat4(1.0F), glm::vec3(x, 0.0F, 0.0F)), scale); }

}// namespace

TEST(MeshInstancesUnit, AnOddNumberOfNegativeScalesMirrors)
{
    EXPECT_FALSE(mirrorsWinding(glm::mat4(1.0F)));
    EXPECT_TRUE(mirrorsWinding(placeAt(0.0F, { -1.0F, 2.0F, 0.5F })));
    EXPECT_FALSE(mirrorsWinding(placeAt(0.0F, { -1.0F, -1.0F, 1.0F })));
}

TEST(MeshInstancesUnit, TheMirroredPlacesComeLastAndEachHalfKeepsItsOrder)
{
    const glm::vec3 mirror(-1.0F, 1.0F, 1.0F);
    std::vector<glm::mat4> places{
        placeAt(0.0F, mirror), placeAt(1.0F, glm::vec3(1.0F)), placeAt(2.0F, mirror), placeAt(3.0F, glm::vec3(1.0F))
    };
    const std::vector<float> sorted{ 1.0F, 3.0F, 0.0F, 2.0F };
    // Every primitive of a mesh sorts the run they share.
    for (int pass = 0; pass < 2; ++pass) {
        sortByWinding(places);
        for (std::size_t i = 0; i < places.size(); ++i) {
            EXPECT_FLOAT_EQ(places[i][3][0], sorted[i]) << "pass " << pass << ", place " << i;
        }
    }
}

TEST(MeshInstancesUnit, AWhollyVisibleMeshIsOneDrawPerWinding)
{
    EXPECT_EQ(visibleRuns({ true, true, true }, 3), (Runs{ { 0, 3 } }));
    EXPECT_EQ(visibleRuns({ true, true, true }, 0), (Runs{ { 0, 3 } }));
    EXPECT_EQ(visibleRuns({ true, true, true }, 2), (Runs{ { 0, 2 }, { 2, 1 } }));
}

TEST(MeshInstancesUnit, AHiddenPlaceBreaksARunAndIsInNone)
{
    EXPECT_EQ(visibleRuns({ false, true, true, false, false, true }, 6), (Runs{ { 1, 2 }, { 5, 1 } }));
    EXPECT_EQ(visibleRuns({ true, false, true, true }, 2), (Runs{ { 0, 1 }, { 2, 2 } })) << "hidden at the change";
    EXPECT_EQ(visibleRuns({ false, true, false, true }, 1), (Runs{ { 1, 1 }, { 3, 1 } }));
    EXPECT_TRUE(visibleRuns({ false, false }, 1).empty());
    EXPECT_TRUE(visibleRuns({}, 0).empty());
}

// One draw has one range of indices, so places at another level of detail need a draw of their own.
TEST(MeshInstancesUnit, AnotherLevelOfDetailBreaksARun)
{
    using Level = std::optional<std::uint32_t>;
    using Run = std::tuple<std::size_t, std::size_t, std::uint32_t>;
    const auto runs_of = [](const std::vector<Level> &levels, std::size_t kept) {
        std::vector<Run> runs;
        forEachVisibleRun(
          levels.size(),
          kept,
          [&](std::size_t place) { return levels[place]; },
          [&](std::size_t first, std::size_t count, std::uint32_t level) { runs.emplace_back(first, count, level); });
        return runs;
    };
    EXPECT_EQ(runs_of({ 0U, 0U, 2U, 2U, 2U, 1U }, 6), (std::vector<Run>{ { 0, 2, 0U }, { 2, 3, 2U }, { 5, 1, 1U } }));
    EXPECT_EQ(runs_of({ 3U, std::nullopt, 3U, 3U }, 3), (std::vector<Run>{ { 0, 1, 3U }, { 2, 1, 3U }, { 3, 1, 3U } }));
    EXPECT_EQ(runs_of({ 1U, 1U, 0U }, 1), (std::vector<Run>{ { 0, 1, 1U }, { 1, 1, 1U }, { 2, 1, 0U } }));
}

// The shader indexes from the pushed address, so an address off by a place draws the neighbours'.
TEST(MeshInstancesUnit, ARunsAddressIsItsFirstPlacesRows)
{
    const MeshInstances instances{ .places = {}, .kept = 0, .rows = 4096 };
    EXPECT_EQ(instances.rowsFrom(0), 4096U);
    EXPECT_EQ(instances.rowsFrom(3), 4096U + 3U * 48U);
}
