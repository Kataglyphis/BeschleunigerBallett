module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "ObjectDescription.hpp"
#include "scene/animation/RigTypes.hpp"

#include "oxidant_bridge/gltf.h"

module kataglyphis.vulkan.model_animator;

import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.punctual_light;

namespace Kataglyphis {

namespace {
    namespace ox = kataglyphis::oxidant::gltf;

    // The bridge writes these in place, so the two layouts must agree field by field.
    static_assert(sizeof(ox::PoseWeight) == sizeof(PoseWeight));
    static_assert(offsetof(ox::PoseWeight, target) == offsetof(PoseWeight, target));
    static_assert(offsetof(ox::PoseWeight, weight) == offsetof(PoseWeight, weight));
    constexpr std::size_t kMatrixFloats = 12;
    static_assert(sizeof(PoseMatrix) == kMatrixFloats * sizeof(float));

    glm::vec3 toVec3(const std::array<float, 3> &value) { return { value[0], value[1], value[2] }; }
}// namespace

PunctualLight toPunctualLight(const ox::GltfLight &source)
{
    PunctualLight light;
    light.kind = static_cast<PunctualLightKind>(source.kind);
    light.color = toVec3(source.color);
    light.intensity = source.intensity;
    light.range = source.range;
    light.position = toVec3(source.position);
    light.direction = toVec3(source.direction);
    light.cosInner = source.cos_inner;
    light.cosOuter = source.cos_outer;
    return light;
}

struct ModelAnimator::Animator
{ rust::Box<ox::SceneAnimator> state; };

ModelAnimator::ModelAnimator(const ox::SceneAnimator &parsed) : animator(std::make_unique<Animator>(parsed.another()))
{}

ModelAnimator::ModelAnimator(const ModelAnimator &other)
  : animator(std::make_unique<Animator>(other.animator->state->another()))
{}

ModelAnimator &ModelAnimator::operator=(const ModelAnimator &other)
{
    if (this != &other) { *this = ModelAnimator(other); }
    return *this;
}

ModelAnimator::ModelAnimator(ModelAnimator &&) noexcept = default;
ModelAnimator &ModelAnimator::operator=(ModelAnimator &&) noexcept = default;
ModelAnimator::~ModelAnimator() = default;

PoseChange ModelAnimator::pose(std::size_t clip, float timeS)
{
    const ox::PoseChange change = animator->state->pose(clip, timeS);
    return PoseChange{ .meshes = change.parts, .lights = change.lights };
}

const ox::SceneAnimator &ModelAnimator::bridged() const { return *animator->state; }

std::size_t ModelAnimator::matrixCount() const { return animator->state->matrix_count(); }

std::size_t ModelAnimator::weightCapacity() const { return animator->state->weight_capacity(); }

bool ModelAnimator::writeMatrices(std::span<PoseMatrix> matrices) const
{
    float *rows = matrices.empty() ? nullptr : &matrices.front().rows.front().x;
    return animator->state->write_matrices(rust::Slice<float>(rows, matrices.size() * kMatrixFloats));
}

bool ModelAnimator::writeWeights(std::span<PoseWeight> weights) const
{
    return animator->state->write_weights(
      rust::Slice<ox::PoseWeight>(reinterpret_cast<ox::PoseWeight *>(weights.data()), weights.size()));
}

void ModelAnimator::movePosed(ox::TraceMesh &mesh) const { mesh.follow_pose(*animator->state); }

std::vector<MeshPose> ModelAnimator::meshPoses() const
{
    std::vector<MeshPose> poses;
    for (const ox::PartPose &part : animator->state->part_poses()) {
        poses.push_back(MeshPose{ .bounds = AABB{ toVec3(part.min), toVec3(part.max) },
          .winding = static_cast<MeshWinding>(part.winding),
          .firstWeight = static_cast<std::uint32_t>(part.first_weight),
          .weightCount = static_cast<std::uint32_t>(part.weight_count) });
    }
    return poses;
}

std::vector<PunctualLight> ModelAnimator::lights() const
{
    std::vector<PunctualLight> lights;
    for (const ox::GltfLight &light : animator->state->posed_lights()) { lights.push_back(toPunctualLight(light)); }
    return lights;
}

}// namespace Kataglyphis
