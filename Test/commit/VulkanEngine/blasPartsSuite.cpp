// One BLAS for a model's still meshes and one for those a clip moves; hits find their mesh through the instance's base.

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "renderer/accelerationStructures/BlasParts.hpp"

namespace {

using Kataglyphis::BlasPart;
using Kataglyphis::blasPartMeshBases;
using Kataglyphis::blasPartsOf;
using Kataglyphis::blasPartsOfModels;
using Counts = std::vector<uint32_t>;

void expectPart(const BlasPart &part, uint32_t model, uint32_t first_mesh, uint32_t mesh_count, bool posed)
{
    EXPECT_EQ(part.model, model);
    EXPECT_EQ(part.firstMesh, first_mesh) << "model " << model;
    EXPECT_EQ(part.meshCount, mesh_count) << "model " << model;
    EXPECT_EQ(part.posed, posed) << "model " << model;
}

}// namespace

TEST(BlasPartsUnit, AStillModelIsOnePartOfAllItsMeshes)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 3, 1 }, Counts{ 0, 0 });
    ASSERT_EQ(parts.size(), 2U);
    expectPart(parts[0], 0, 0, 3, false);
    expectPart(parts[1], 1, 0, 1, false);
}

// The posed meshes are a model's last ones, so the still BLAS keeps meshes 0.. and is never updated.
TEST(BlasPartsUnit, AnAnimatedModelSplitsOffTheMeshesAClipMoves)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 5, 2 }, Counts{ 3, 0 });
    ASSERT_EQ(parts.size(), 3U);
    expectPart(parts[0], 0, 0, 2, false);
    expectPart(parts[1], 0, 2, 3, true);
    expectPart(parts[2], 1, 0, 2, false);
}

TEST(BlasPartsUnit, AModelWithoutStillMeshesHasNoEmptyPart)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 2 }, Counts{ 2 });
    ASSERT_EQ(parts.size(), 1U);
    expectPart(parts[0], 0, 0, 2, true);
}

// Meshes that share their places are one BLAS that the TLAS names once per place, so another run is another BLAS.
TEST(BlasPartsUnit, StillMeshesSplitWhereTheirPlacesChange)
{
    const std::vector<Counts> runs{ { 1, 2, 2, 1 }, { 3 } };
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 12, 3 }, Counts{ 6, 0 }, runs);
    ASSERT_EQ(parts.size(), 6U);
    expectPart(parts[0], 0, 0, 1, false);
    expectPart(parts[1], 0, 1, 2, false);
    expectPart(parts[2], 0, 3, 2, false);
    expectPart(parts[3], 0, 5, 1, false);
    expectPart(parts[4], 0, 6, 6, true);
    expectPart(parts[5], 1, 0, 3, false);
    EXPECT_EQ(blasPartMeshBases(parts, Counts{ 0, 12 }), (Counts{ 0, 1, 3, 5, 6, 12 }));
}

// Runs past the still meshes would hand a posed one to a BLAS that no pose updates.
TEST(BlasPartsUnit, RunsAreHeldToTheStillMeshesAndLeaveNoneOut)
{
    const std::vector<BlasPart> long_runs = blasPartsOf(Counts{ 4 }, Counts{ 2 }, std::vector<Counts>{ { 1, 5 } });
    ASSERT_EQ(long_runs.size(), 3U);
    expectPart(long_runs[1], 0, 1, 1, false);
    expectPart(long_runs[2], 0, 2, 2, true);
    const std::vector<BlasPart> short_runs = blasPartsOf(Counts{ 4 }, Counts{ 0 }, std::vector<Counts>{ { 1 } });
    ASSERT_EQ(short_runs.size(), 2U);
    expectPart(short_runs[1], 0, 1, 3, false);
}

// Every model keeps a TLAS instance, also an empty one, as before the split.
TEST(BlasPartsUnit, AModelWithoutMeshesKeepsItsOnePart)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 0, 1 }, Counts{ 0, 0 });
    ASSERT_EQ(parts.size(), 2U);
    expectPart(parts[0], 0, 0, 0, false);
    expectPart(parts[1], 1, 0, 1, false);
}

// More posed meshes than a model has would wrap the still count around.
TEST(BlasPartsUnit, PosedCountsPastAModelsMeshesOrMissingAreHeldToThem)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 2, 4 }, Counts{ 9 });
    ASSERT_EQ(parts.size(), 2U);
    expectPart(parts[0], 0, 0, 2, true);
    expectPart(parts[1], 1, 0, 4, false);
}

// An appended model keeps the BLAS of every earlier one, which may be two apiece.
TEST(BlasPartsUnit, ThePartsOfTheLeadingModelsAreCountedNotTheModels)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 5, 2, 1 }, Counts{ 3, 0, 1 });
    ASSERT_EQ(parts.size(), 4U);
    EXPECT_EQ(blasPartsOfModels(parts, 0), 0U);
    EXPECT_EQ(blasPartsOfModels(parts, 1), 2U);
    EXPECT_EQ(blasPartsOfModels(parts, 2), 3U);
    EXPECT_EQ(blasPartsOfModels(parts, 3), 4U);
    EXPECT_EQ(blasPartsOfModels(parts, 9), 4U);
    EXPECT_EQ(blasPartsOfModels({}, 1), 0U);
}

// The custom index plus GeometryIndex() names the object description, one per mesh across the scene.
TEST(BlasPartsUnit, APosedPartsBaseSkipsItsModelsStillMeshes)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 5, 2 }, Counts{ 3, 2 });
    EXPECT_EQ(blasPartMeshBases(parts, Counts{ 0, 5 }), (Counts{ 0, 2, 5 }));
}

// A hit names a TLAS instance, and the path tracer looks up which place of the mesh that is.
TEST(BlasPartsUnit, EachMeshNamesItsPartsFirstInstance)
{
    const std::vector<BlasPart> parts = blasPartsOf(Counts{ 5, 2 }, Counts{ 3, 0 });
    ASSERT_EQ(parts.size(), 3U);
    EXPECT_EQ(Kataglyphis::meshFirstInstances(parts, Counts{ 4, 1, 2 }), (Counts{ 0, 0, 4, 4, 4, 5, 5 }));
    EXPECT_TRUE(Kataglyphis::meshFirstInstances({}, {}).empty());
}
