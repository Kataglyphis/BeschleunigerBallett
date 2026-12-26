// OxidANT poses, C++ carries: the rig's arrays and every pose of one file, read as pose_vertices.slang reads them.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/glm.hpp>

#include "ObjectDescription.hpp"
#include "RepoFiles.hpp"
#include "scene/animation/RigTypes.hpp"

import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.vertex;

namespace {

using Kataglyphis::GltfLoader;
using Kataglyphis::MeshPose;
using Kataglyphis::ModelAnimator;
using Kataglyphis::ParsedRig;
using Kataglyphis::PoseMatrix;
using Kataglyphis::PoseWeight;
using Kataglyphis::PunctualLight;
using Kataglyphis::RigPart;
using Kataglyphis::RigVertex;
using Kataglyphis::TestSupport::oxidantGltfFixture;

// moving_parts.gltf: a floor and a wall no clip moves, then a sliding cube, a bending bar and a morphing cube.
constexpr std::size_t kSlider = 0;
constexpr std::size_t kBar = 1;
constexpr std::size_t kGrower = 2;
constexpr std::size_t kMoveClip = 0;
constexpr std::size_t kMirrorClip = 1;
constexpr std::size_t kPastTheClips = 9;

class ModelAnimatorUnit : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(loader.parseCpu(oxidantGltfFixture("moving_parts.gltf")));
        ASSERT_NE(loader.getRig(), nullptr) << "a file with clips came without a rig";
        ASSERT_EQ(loader.getRig()->parts.size(), 3U);
    }

    [[nodiscard]] const ParsedRig &rig() const { return *loader.getRig(); }
    [[nodiscard]] ModelAnimator animator() const { return rig().animator; }
    [[nodiscard]] std::size_t vertexCount(const RigPart &part) const
    { return loader.getMeshRanges()[part.mesh].vertexCount; }

    GltfLoader loader;
};

struct PosedVertex
{
    glm::vec3 position;
    glm::vec3 normal;
};

glm::vec3 transformed(const PoseMatrix &matrix, const glm::vec4 &value)
{ return { glm::dot(matrix.rows[0], value), glm::dot(matrix.rows[1], value), glm::dot(matrix.rows[2], value) }; }

glm::vec3 normalTransformed(const PoseMatrix &matrix, const glm::vec3 &normal)
{
    glm::mat3 linear(1.0F);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            linear[column][row] = matrix.rows[static_cast<std::size_t>(row)][column];
        }
    }
    return glm::normalize(glm::transpose(glm::inverse(linear)) * normal);
}

// pose_vertices.slang on the CPU, over the arrays the pass uploads and the pose it writes.
std::vector<PosedVertex>
  posedVertices(const ParsedRig &rig, const ModelAnimator &animator, const RigPart &part, std::size_t vertex_count)
{
    std::vector<PoseMatrix> matrices(animator.matrixCount());
    std::vector<PoseWeight> weights(animator.weightCapacity());
    EXPECT_TRUE(animator.writeMatrices(matrices));
    EXPECT_TRUE(animator.writeWeights(weights));
    const MeshPose pose = animator.meshPoses()[static_cast<std::size_t>(&part - rig.parts.data())];

    std::vector<PosedVertex> posed;
    for (std::size_t v = 0; v < vertex_count; ++v) {
        RigVertex vertex = rig.vertices[part.firstVertex + v];
        for (std::size_t w = 0; w < pose.weightCount; ++w) {
            const PoseWeight &weight = weights[pose.firstWeight + w];
            const Kataglyphis::RigDelta &delta = rig.deltas[part.firstDelta + weight.target * vertex_count + v];
            vertex.position += weight.weight * delta.position;
            vertex.normal += weight.weight * delta.normal;
        }
        const float total = vertex.weights.x + vertex.weights.y + vertex.weights.z + vertex.weights.w;
        PoseMatrix matrix = matrices[part.firstMatrix];
        if (total > 1e-4F) {
            matrix = PoseMatrix{};
            for (std::size_t j = 0; j < vertex.joints.size(); ++j) {
                const PoseMatrix &joint = matrices[part.firstMatrix + 1U + vertex.joints[j]];
                const float share = vertex.weights[static_cast<glm::length_t>(j)] / total;
                for (std::size_t row = 0; row < matrix.rows.size(); ++row) {
                    matrix.rows[row] += share * joint.rows[row];
                }
            }
        }
        posed.push_back(PosedVertex{
          transformed(matrix, glm::vec4(vertex.position, 1.0F)), normalTransformed(matrix, vertex.normal) });
    }
    return posed;
}

glm::vec3 centreOf(const MeshPose &pose) { return (pose.bounds.min + pose.bounds.max) * 0.5F; }

}// namespace

TEST_F(ModelAnimatorUnit, TheClipsAndTheMeshesTheyMoveCrossTheBridge)
{
    ASSERT_EQ(rig().clips.size(), 2U);
    EXPECT_EQ(rig().clips[kMoveClip].name, "move");
    EXPECT_FLOAT_EQ(rig().clips[kMoveClip].durationS, 2.0F);
    EXPECT_EQ(rig().clips[kMirrorClip].name, "mirror");
    EXPECT_FLOAT_EQ(rig().clips[kMirrorClip].durationS, 1.0F);

    // The posed meshes are the model's last ones: what no clip moves keeps its own acceleration structure.
    ASSERT_EQ(loader.getMeshRanges().size(), 4U);
    EXPECT_EQ(loader.getMeshRanges()[0].instanceCount, 2U) << "the floor and the wall are one mesh";
    std::size_t rig_vertices = 0;
    for (std::size_t i = 0; i < rig().parts.size(); ++i) {
        EXPECT_EQ(rig().parts[i].mesh, 1U + i);
        EXPECT_EQ(rig().parts[i].firstVertex, rig_vertices);
        rig_vertices += vertexCount(rig().parts[i]);
    }
    EXPECT_EQ(rig().vertices.size(), rig_vertices);
    EXPECT_EQ(rig().deltas.size(), 2U * vertexCount(rig().parts[kGrower])) << "two morph targets on one mesh";
}

TEST(ModelAnimatorStillUnit, AFileWithoutAClipHasNoRig)
{
    GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(oxidantGltfFixture("cube.glb")));
    EXPECT_EQ(loader.getRig(), nullptr);
}

// The still arrays are the file's pose, so posing there must give them back: a wrong matrix order or stride would not.
TEST_F(ModelAnimatorUnit, TheFilesPoseReproducesTheUploadedVertices)
{
    ModelAnimator posed = animator();
    ASSERT_TRUE(posed.pose(kPastTheClips, 0.0F).meshes);
    for (const RigPart &part : rig().parts) {
        const auto &range = loader.getMeshRanges()[part.mesh];
        const std::vector<PosedVertex> vertices = posedVertices(rig(), posed, part, range.vertexCount);
        for (std::size_t v = 0; v < vertices.size(); ++v) {
            const Vertex &uploaded = loader.getVertices()[range.vertexBase + v];
            EXPECT_LT(glm::distance(vertices[v].position, uploaded.position), 1e-5F)
              << "mesh " << part.mesh << ", vertex " << v;
            EXPECT_LT(glm::distance(vertices[v].normal, glm::normalize(uploaded.normal)), 1e-4F)
              << "mesh " << part.mesh << ", vertex " << v;
        }
    }
}

// Culling, the cascades and the light cubes trust the box: a vertex outside it disappears at some angle.
TEST_F(ModelAnimatorUnit, EveryPosedVertexLiesInItsMeshsBox)
{
    ModelAnimator posed = animator();
    for (const std::size_t clip : { kMoveClip, kMirrorClip, kPastTheClips }) {
        for (const float time : { 0.0F, 0.3F, 0.7F, 1.0F, 1.6F, 2.0F }) {
            posed.pose(clip, time);
            const std::vector<MeshPose> poses = posed.meshPoses();
            ASSERT_EQ(poses.size(), rig().parts.size());
            for (std::size_t i = 0; i < poses.size(); ++i) {
                const RigPart &part = rig().parts[i];
                ASSERT_TRUE(poses[i].bounds.isValid());
                glm::vec3 low(std::numeric_limits<float>::max());
                glm::vec3 high(std::numeric_limits<float>::lowest());
                for (const PosedVertex &vertex : posedVertices(rig(), posed, part, vertexCount(part))) {
                    low = glm::min(low, vertex.position);
                    high = glm::max(high, vertex.position);
                }
                const glm::vec3 slack(1e-4F);
                EXPECT_TRUE(glm::all(glm::lessThanEqual(poses[i].bounds.min - slack, low))
                            && glm::all(glm::lessThanEqual(high, poses[i].bounds.max + slack)))
                  << "part " << i << " leaves its box at " << time << " s of clip " << clip;
                // A box that holds everything culls nothing: at most 40 % wider than the mesh along each axis.
                EXPECT_TRUE(
                  glm::all(glm::lessThanEqual(poses[i].bounds.max - poses[i].bounds.min, (high - low) * 1.4F)))
                  << "part " << i << "'s box is far wider than its vertices at " << time << " s of clip " << clip;
            }
        }
    }
}

TEST_F(ModelAnimatorUnit, AClipSlidesBendsAndMorphsItsMeshes)
{
    ModelAnimator posed = animator();
    ASSERT_TRUE(posed.pose(kMoveClip, 0.0F).meshes);
    const std::vector<MeshPose> start = posed.meshPoses();
    ASSERT_TRUE(posed.pose(kMoveClip, 1.0F).meshes);
    const std::vector<MeshPose> middle = posed.meshPoses();

    EXPECT_NEAR(centreOf(start[kSlider]).y, -0.5F, 1e-4F);
    EXPECT_NEAR(centreOf(middle[kSlider]).y, 0.7F, 1e-4F);
    // The bar stands on its root and leans to +x at its middle joint.
    EXPECT_NEAR(start[kBar].bounds.max.x, 0.25F, 1e-4F);
    EXPECT_GT(middle[kBar].bounds.max.x, 0.8F);
    EXPECT_LT(middle[kBar].bounds.max.y, start[kBar].bounds.max.y - 0.2F);
    // Both morph targets are off at the start, so the pass has none to add; at 1 s it adds both.
    EXPECT_EQ(start[kGrower].weightCount, 0U);
    EXPECT_EQ(middle[kGrower].weightCount, 2U);
    EXPECT_GT(middle[kGrower].bounds.max.y, start[kGrower].bounds.max.y + 0.5F);
}

// The raster passes cull by it and the traced ones take the front face from it.
TEST_F(ModelAnimatorUnit, OnlyAPoseThatMirrorsAMeshReversesItsWinding)
{
    ModelAnimator posed = animator();
    const auto reversed = [&posed](std::size_t clip, float time) {
        posed.pose(clip, time);
        std::array<bool, 3> flags{};
        const std::vector<MeshPose> poses = posed.meshPoses();
        for (std::size_t i = 0; i < flags.size(); ++i) { flags[i] = poses[i].winding == MeshWinding::Reversed; }
        return flags;
    };
    EXPECT_EQ(reversed(kMirrorClip, 0.25F), (std::array{ false, false, false }));
    EXPECT_EQ(reversed(kMirrorClip, 0.75F), (std::array{ true, false, false }));
    EXPECT_EQ(reversed(kMoveClip, 0.75F), (std::array{ false, false, false }));
}

// skinned_mirroring.gltf: two cubes in one mesh, a joint each, of which the clip mirrors one.
TEST_F(ModelAnimatorUnit, APoseThatMirrorsSomeJointsLeavesTheWindingUnsure)
{
    GltfLoader skinned;
    ASSERT_TRUE(skinned.parseCpu(oxidantGltfFixture("skinned_mirroring.gltf")));
    ASSERT_NE(skinned.getRig(), nullptr);
    ModelAnimator posed = skinned.getRig()->animator;
    posed.pose(0, 0.25F);
    EXPECT_EQ(posed.meshPoses().at(0).winding, MeshWinding::Kept);
    posed.pose(0, 0.75F);
    EXPECT_EQ(posed.meshPoses().at(0).winding, MeshWinding::Unsure);
}

TEST_F(ModelAnimatorUnit, ALightOnAMovedNodeMovesWithIt)
{
    ModelAnimator posed = animator();
    EXPECT_FALSE(posed.pose(kMoveClip, 0.0F).lights) << "the clip starts with the lamp where the file has it";
    const std::vector<PunctualLight> start = posed.lights();
    ASSERT_TRUE(posed.pose(kMoveClip, 1.0F).lights);
    const std::vector<PunctualLight> middle = posed.lights();
    ASSERT_EQ(start.size(), 1U);
    ASSERT_EQ(middle.size(), 1U);
    EXPECT_NEAR(start[0].position.x, -1.5F, 1e-5F);
    EXPECT_NEAR(middle[0].position.x, 1.5F, 1e-5F);
    // All but the place is the file's.
    EXPECT_EQ(middle[0].color, loader.getPunctualLights()[0].color);
    EXPECT_EQ(middle[0].intensity, loader.getPunctualLights()[0].intensity);
}

// A paused clip asks for the same pose every frame; a change reported there would restart the path tracer's mean.
TEST_F(ModelAnimatorUnit, TheSamePoseAgainReportsNoChange)
{
    ModelAnimator posed = animator();
    const Kataglyphis::PoseChange first = posed.pose(kMoveClip, 0.5F);
    EXPECT_TRUE(first.meshes && first.lights);
    const Kataglyphis::PoseChange again = posed.pose(kMoveClip, 0.5F);
    EXPECT_FALSE(again.meshes || again.lights);
}

// A replaced model and the parse it came from must not pose each other.
TEST_F(ModelAnimatorUnit, EveryCopyPosesOnItsOwn)
{
    ModelAnimator one = animator();
    ModelAnimator other = one;
    one.pose(kMoveClip, 1.0F);
    other.pose(kMoveClip, 0.0F);
    EXPECT_NEAR(centreOf(one.meshPoses()[kSlider]).y, 0.7F, 1e-4F);
    EXPECT_NEAR(centreOf(other.meshPoses()[kSlider]).y, -0.5F, 1e-4F);
    EXPECT_TRUE(animator().meshPoses().empty()) << "the parse itself was posed";
}

// The pass writes straight into mapped memory, so a short buffer must stay as it was instead of being overrun.
TEST_F(ModelAnimatorUnit, ABufferTooShortForThePoseIsLeftUntouched)
{
    ModelAnimator posed = animator();
    std::vector<PoseMatrix> matrices(posed.matrixCount());
    EXPECT_FALSE(posed.writeMatrices(matrices)) << "nothing is posed yet";
    posed.pose(kMoveClip, 1.0F);
    ASSERT_GE(matrices.size(), 5U) << "one matrix for each rigid mesh, and three for a skin of two joints";
    const std::span<PoseMatrix> short_matrices(matrices.data(), matrices.size() - 1U);
    EXPECT_FALSE(posed.writeMatrices(short_matrices));
    EXPECT_TRUE(std::all_of(matrices.begin(), matrices.end(), [](const PoseMatrix &matrix) {
        return matrix.rows[0] == glm::vec4(0.0F) && matrix.rows[1] == glm::vec4(0.0F)
               && matrix.rows[2] == glm::vec4(0.0F);
    }));
    EXPECT_TRUE(posed.writeMatrices(matrices));

    ASSERT_EQ(posed.weightCapacity(), 2U);
    std::array<PoseWeight, 1> one_weight{};
    EXPECT_FALSE(posed.writeWeights(one_weight));
    EXPECT_EQ(one_weight[0].weight, 0.0F);
}
