module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "renderer/PoseDispatch.hpp"
#include "renderer/pushConstants/PushConstantPose.hpp"
#include "scene/animation/RigTypes.hpp"

module kataglyphis.vulkan.pose_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.model_animator;
import kataglyphis.vulkan.model_rig;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.shader_helper;

namespace {
using Kataglyphis::VulkanRendererInternals::PushConstantPose;

constexpr vk::PipelineStageFlags2 kCompute = vk::PipelineStageFlagBits2::eComputeShader;

// The stages that read the posed vertices: draws, the pose itself, and on a tracing device the builds and hits.
auto vertexReaders(bool traces) -> vk::PipelineStageFlags2
{
    const vk::PipelineStageFlags2 drawn = vk::PipelineStageFlagBits2::eVertexAttributeInput | kCompute;
    return traces ? drawn | vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR
                      | vk::PipelineStageFlagBits2::eRayTracingShaderKHR
                  : drawn;
}
}// namespace

Kataglyphis::VulkanRendererInternals::PosePass::PosePass() = default;

void Kataglyphis::VulkanRendererInternals::PosePass::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t imageCount)
{
    device = in_device;
    recreateFrameResources(imageCount);
    createPipeline();
}

void Kataglyphis::VulkanRendererInternals::PosePass::recreateFrameResources(uint32_t imageCount)
{
    // Filled by the image's first pose, so a scene without a clip costs nothing.
    frames.resize(imageCount);
}

void Kataglyphis::VulkanRendererInternals::PosePass::createPipeline()
{
    // The kernel reads and writes by address; without them ModelRig::upload leaves no model a rig.
    if (!device->supportsBufferDeviceAddress()) { return; }
    const std::array<vk::PushConstantRange, 1> push_constants = { vk::PushConstantRange{
      vk::ShaderStageFlagBits::eCompute, 0, sizeof(PushConstantPose) } };
    const ComputePipelineHandles handles = createComputePipeline(
      device, "Resources/ShadersSlang/build/spirv/compute/pose_vertices.pose_main.spv", {}, push_constants);
    pipelineLayout = handles.layout;
    pipeline = handles.pipeline;
}

void Kataglyphis::VulkanRendererInternals::PosePass::shaderHotReload()
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    createPipeline();
}

bool Kataglyphis::VulkanRendererInternals::PosePass::reserve(PoseBuffer &target,
  const debug::ObjectName &name,
  std::size_t count,
  std::size_t stride)
{
    if (target.capacity < count) {
        target.buffer.create(device,
          name,
          count * stride,
          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
          vk::MemoryAllocateFlagBits::eDeviceAddress,
          vk::MemoryPropertyFlagBits::eDeviceLocal);
        target.capacity = count;
        target.address = device->getBufferDeviceAddress(vk::BufferDeviceAddressInfo{ target.buffer.getBuffer() });
    }
    return target.buffer.getMappedData() != nullptr;
}

void Kataglyphis::VulkanRendererInternals::PosePass::recordPose(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  const Kataglyphis::Scene &scene)
{
    if (imageIndex >= frames.size() || !pipeline) { return; }
    std::size_t matrix_count = 0;
    std::size_t weight_count = 0;
    for (const std::shared_ptr<Model> &model : scene.get_model_list()) {
        if (const ModelRig *rig = model->getRig()) {
            matrix_count += rig->getAnimator().matrixCount();
            weight_count += rig->getAnimator().weightCapacity();
        }
    }
    if (matrix_count == 0) { return; }
    PoseBuffer &matrices = frames[imageIndex].matrices;
    PoseBuffer &weights = frames[imageIndex].weights;
    // Room for one even in a scene without any: llvmpipe loads through the address though the kernel's loop is empty.
    const std::size_t weight_room = std::max<std::size_t>(weight_count, 1);
    if (!reserve(matrices, debug::ObjectName("pose matrices", imageIndex), matrix_count, sizeof(PoseMatrix))
        || !reserve(weights, debug::ObjectName("pose weights", imageIndex), weight_room, sizeof(PoseWeight))) {
        spdlog::error("PosePass::recordPose: the pose buffers of image {} are not mapped.", imageIndex);
        return;
    }
    const std::span<PoseMatrix> mapped_matrices(
      static_cast<PoseMatrix *>(matrices.buffer.getMappedData()), matrix_count);
    const std::span<PoseWeight> mapped_weights(static_cast<PoseWeight *>(weights.buffer.getMappedData()), weight_count);

    const bool traces = device->supportsHardwareAcceleratedRRT();
    // Earlier frames drew, traced and built from the vertices, and the last pose wrote them.
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vertexReaders(traces),
      vk::AccessFlagBits2::eShaderStorageWrite,
      kCompute,
      vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);

    std::size_t first_matrix = 0;
    std::size_t first_weight = 0;
    for (const std::shared_ptr<Model> &model : scene.get_model_list()) {
        const ModelRig *rig = model->getRig();
        if (rig == nullptr) { continue; }
        const ModelAnimator &animator = rig->getAnimator();
        // Neither is written before the model's first pose, and then its vertices are still the file's.
        const bool posed = animator.writeMatrices(mapped_matrices.subspan(first_matrix, animator.matrixCount()))
                           && animator.writeWeights(mapped_weights.subspan(first_weight, animator.weightCapacity()));
        const std::vector<MeshPose> &poses = rig->getMeshPoses();
        const std::size_t part_count = posed ? std::min(rig->getParts().size(), poses.size()) : 0;
        for (std::size_t i = 0; i < part_count; ++i) {
            const RigPart &part = rig->getParts()[i];
            Mesh *mesh = model->getMesh(part.mesh);
            if (mesh == nullptr) { continue; }
            PushConstantPose push{ .rig_vertices = rig->vertexAddress(part),
                .rig_deltas = rig->deltaAddress(part),
                .matrices = matrices.address + ((first_matrix + part.firstMatrix) * sizeof(PoseMatrix)),
                .weights = weights.address + ((first_weight + poses[i].firstWeight) * sizeof(PoseWeight)),
                .vertices = mesh->getObjectDescription().vertex_address,
                .last_positions = rig->lastPositionAddress(part),
                .vertex_count = mesh->getVertexCount(),
                .weight_count = poses[i].weightCount,
                .first_vertex = 0 };
            for (const PoseDispatch &dispatch : Kataglyphis::planPoseDispatches(push.vertex_count)) {
                push.first_vertex = dispatch.first_vertex;
                commandBuffer.pushConstants(
                  pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(PushConstantPose), &push);
                commandBuffer.dispatch(dispatch.groups, 1, 1);
            }
        }
        first_matrix += animator.matrixCount();
        first_weight += animator.weightCapacity();
    }

    // The builds read their triangles as a shader read (vkCmdBuildAccelerationStructuresKHR's input-buffer rule).
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      kCompute,
      vk::AccessFlagBits2::eShaderStorageWrite,
      vertexReaders(traces),
      vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eShaderRead);
}

void Kataglyphis::VulkanRendererInternals::PosePass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    frames.clear();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::PosePass::~PosePass() { cleanUp(); }
