// Otherwise only reached through GPU rendering; the traps are vertexBase re-basing and half-open bounds.

#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <vector>

import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.model_assembly;
import kataglyphis.vulkan.vertex;

using Kataglyphis::MeshLevel;
using Kataglyphis::MeshLevelArrays;
using Kataglyphis::MeshLevelRange;
using Kataglyphis::MeshRange;
using Kataglyphis::meshRangeFits;
using Kataglyphis::rebaseIndices;

// The upload re-bases a range's indices straight into the staging memory, without a slice.
TEST(MeshRangeSlice, RebaseWritesTheRangesIndicesRelativeToItsFirstVertex)
{
    const std::vector<unsigned int> indices = { 0, 1, 2, 3, 4, 5, 3, 5, 4 };
    const MeshRange range{ 3, 3, 3, 6, 1, 2 };
    std::vector<unsigned int> staged(range.indexCount, 99U);

    // A vector of its own: clang-cl refuses std::span::subspan here, once an imported module has used it.
    const std::vector<unsigned int> slice(indices.begin() + 3, indices.begin() + 9);
    ASSERT_EQ(slice.size(), range.indexCount);
    rebaseIndices(slice, static_cast<unsigned int>(range.vertexBase), staged);

    const std::vector<unsigned int> expected = { 0, 1, 2, 0, 2, 1 };
    EXPECT_EQ(staged, expected);
}

TEST(MeshRangeSlice, RebaseNeverWritesPastItsOutput)
{
    const std::vector<unsigned int> indices = { 5, 6, 7 };
    std::vector<unsigned int> staged = { 99U, 99U, 42U };

    rebaseIndices(indices, 5U, std::span(staged).first(2));

    const std::vector<unsigned int> expected = { 0, 1, 42 };
    EXPECT_EQ(staged, expected);
}

// Both upload paths decide with meshRangeFits whether a range gets its mesh or an empty one.
TEST(MeshRangeSlice, ARangeFitsUpToTheEndOfEachArrayAndNotOnePast)
{
    EXPECT_TRUE(meshRangeFits(MeshRange{ 0, 3, 0, 3, 0, 1 }, 3, 3, 1));
    EXPECT_TRUE(meshRangeFits(MeshRange{ 3, 0, 3, 0, 1, 0 }, 3, 3, 1)) << "an empty range at the ends fits";
    EXPECT_FALSE(meshRangeFits(MeshRange{ 1, 3, 0, 3, 0, 1 }, 3, 3, 1)) << "vertices one past the end";
    EXPECT_FALSE(meshRangeFits(MeshRange{ 0, 3, 1, 3, 0, 1 }, 3, 3, 1)) << "indices one past the end";
    EXPECT_FALSE(meshRangeFits(MeshRange{ 0, 3, 0, 3, 1, 1 }, 3, 3, 1)) << "triangles one past the end";
    EXPECT_FALSE(meshRangeFits(MeshRange{ 4, 0, 0, 3, 0, 1 }, 3, 3, 1)) << "a base past the end must not wrap";
}

// Two meshes' levels in one set of arrays; an index of a level counts from the level's own first vertex.
TEST(MeshRangeSlice, AMeshTakesItsOwnLevelsUpToTheFirstThatDoesNotFit)
{
    const std::vector<Vertex> vertices(9);
    const std::vector<unsigned int> indices = { 0, 1, 2, 2, 1, 0, 0, 2, 1 };
    const std::vector<unsigned int> materialIndex = { 4, 5, 6 };
    MeshLevelArrays levels{ .vertices = vertices,
        .indices = { indices.data(), indices.size() },
        .materialIndex = { materialIndex.data(), materialIndex.size() },
        .ranges = { MeshLevelRange{ 0, 3, 0, 3, 0, 1, 0.1F },
          MeshLevelRange{ 3, 3, 3, 3, 1, 1, 0.2F },
          MeshLevelRange{ 6, 3, 6, 3, 2, 1, 0.4F } } };
    MeshRange mesh{ 0, 3, 0, 3, 0, 1 };
    EXPECT_TRUE(Kataglyphis::meshLevelsOf(mesh, levels).empty()) << "a mesh without levels got another's";

    mesh.firstLevel = 1;
    mesh.levelCount = 2;
    const std::vector<MeshLevel> own = Kataglyphis::meshLevelsOf(mesh, levels);
    ASSERT_EQ(own.size(), 2U);
    EXPECT_EQ(own[0].vertices.data(), vertices.data() + 3);
    EXPECT_EQ(own[0].vertices.size(), 3U);
    EXPECT_EQ(own[0].indices.span()[0], 2U);
    EXPECT_EQ(own[0].indices.size, 3U);
    EXPECT_EQ(own[0].materialIndex.span()[0], 5U);
    EXPECT_FLOAT_EQ(own[0].error, 0.2F);
    EXPECT_EQ(own[1].materialIndex.span()[0], 6U);
    EXPECT_FLOAT_EQ(own[1].error, 0.4F);

    levels.ranges[2].indexCount = 4;
    EXPECT_EQ(Kataglyphis::meshLevelsOf(mesh, levels).size(), 1U) << "a level reads past the arrays";
    levels.ranges[1].vertexBase = 8;
    EXPECT_TRUE(Kataglyphis::meshLevelsOf(mesh, levels).empty()) << "a coarser level stands in for a broken finer one";
    mesh.firstLevel = 7;
    EXPECT_TRUE(Kataglyphis::meshLevelsOf(mesh, levels).empty()) << "levels past the end";
}
