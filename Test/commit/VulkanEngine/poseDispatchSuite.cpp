// pose_vertices.slang poses kPoseWorkgroupSize vertices a group; a plan that misses one leaves it at an older pose.

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <vector>

#include "renderer/PoseDispatch.hpp"

namespace {

using Kataglyphis::kPoseDispatchGroups;
using Kataglyphis::kPoseDispatchVertices;
using Kataglyphis::kPoseWorkgroupSize;
using Kataglyphis::planPoseDispatches;
using Kataglyphis::PoseDispatch;

// The dispatches follow on one another, none asks for more groups than a device must take, and all are covered.
void expectCovers(uint32_t vertices)
{
    uint64_t covered = 0;
    for (const PoseDispatch &dispatch : planPoseDispatches(vertices)) {
        EXPECT_EQ(dispatch.first_vertex, covered) << vertices << " vertices";
        EXPECT_GE(dispatch.groups, 1U) << vertices << " vertices";
        EXPECT_LE(dispatch.groups, kPoseDispatchGroups) << vertices << " vertices";
        covered += uint64_t{ dispatch.groups } * kPoseWorkgroupSize;
    }
    EXPECT_GE(covered, vertices);
    EXPECT_LT(covered, uint64_t{ vertices } + kPoseWorkgroupSize) << "a group with no vertex to pose";
}

}// namespace

TEST(PoseDispatchUnit, NoVertexNeedsNoDispatch) { EXPECT_TRUE(planPoseDispatches(0).empty()); }

TEST(PoseDispatchUnit, EveryVertexIsPosedOnce)
{
    for (const uint32_t vertices : { 1U, 63U, 64U, 65U, 100000U, kPoseDispatchVertices - 1U, kPoseDispatchVertices }) {
        expectCovers(vertices);
        EXPECT_EQ(planPoseDispatches(vertices).size(), 1U) << vertices << " vertices";
    }
}

// 4,194,240 vertices are all one dispatch reaches on the smallest device the spec allows.
TEST(PoseDispatchUnit, AMeshPastOneDispatchsReachTakesSeveral)
{
    expectCovers(kPoseDispatchVertices + 1U);
    EXPECT_EQ(planPoseDispatches(kPoseDispatchVertices + 1U).size(), 2U);
    expectCovers(3U * kPoseDispatchVertices);
    expectCovers(std::numeric_limits<uint32_t>::max());
}
