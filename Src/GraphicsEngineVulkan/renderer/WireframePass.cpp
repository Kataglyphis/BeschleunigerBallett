module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/SceneDepth.hpp"
#include "common/Utilities.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"

module kataglyphis.vulkan.wireframe_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.buffer_manager;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.vertex;

namespace {
constexpr vk::ShaderStageFlags kPushStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;

uint32_t indexCountOf(const Kataglyphis::Mesh *mesh) { return mesh != nullptr ? mesh->getIndexCount() : 0U; }

// The scene's index buffers one after another, in the order of the flat mesh index; empty when the copy failed.
std::vector<uint32_t> readIndicesBack(const std::shared_ptr<Kataglyphis::VulkanDevice> &device,
  vk::CommandPool commandPool,
  const std::vector<Kataglyphis::Mesh *> &meshes,
  std::size_t indexCount)
{
    using Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer;
    using Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer;
    if (indexCount == 0) { return {}; }
    Kataglyphis::VulkanBuffer readback;
    readback.create(device,
      "wireframe index readback",
      indexCount * sizeof(uint32_t),
      vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      {},
      vk::MemoryPropertyFlagBits::eHostCached);
    vk::CommandBuffer commands = beginCommandBuffer(device->getLogicalDevice(), commandPool);
    if (!commands) { return {}; }

    // The upload that wrote them may still run on this queue.
    Kataglyphis::recordMemoryBarrier(commands,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eMemoryWrite,
      vk::PipelineStageFlagBits2::eCopy,
      vk::AccessFlagBits2::eTransferRead);
    vk::DeviceSize offset = 0;
    for (Kataglyphis::Mesh *mesh : meshes) {
        const vk::DeviceSize bytes = vk::DeviceSize{ indexCountOf(mesh) } * sizeof(uint32_t);
        if (bytes == 0) { continue; }
        commands.copyBuffer(mesh->getIndexBuffer(), readback.getBuffer(), vk::BufferCopy{ 0, offset, bytes });
        offset += bytes;
    }
    Kataglyphis::recordBufferBarrier(commands,
      Kataglyphis::buildBufferMemoryBarrier(readback.getBuffer(),
        vk::PipelineStageFlagBits2::eCopy,
        vk::AccessFlagBits2::eTransferWrite,
        vk::PipelineStageFlagBits2::eHost,
        vk::AccessFlagBits2::eHostRead));
    const auto *mapped = static_cast<const uint32_t *>(readback.getMappedData());
    if (!endAndSubmitCommandBuffer(device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), commands)
        || mapped == nullptr) {
        return {};
    }
    return { mapped, mapped + indexCount };
}
}// namespace

Kataglyphis::VulkanRendererInternals::WireframePass::WireframePass() = default;

void Kataglyphis::VulkanRendererInternals::WireframePass::init(const std::shared_ptr<VulkanDevice> &in_device,
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts,
  vk::Format colorFormat,
  vk::Format depthFormat)
{
    device = in_device;
    color_format = colorFormat;
    depth_format = depthFormat;
    createPipeline(descriptorSetLayouts);
}

void Kataglyphis::VulkanRendererInternals::WireframePass::shaderHotReload(
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    createPipeline(descriptorSetLayouts);
}

void Kataglyphis::VulkanRendererInternals::WireframePass::createPipeline(
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    // Relative path: the engine runs from the repo root.
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/rasterizer/";
    // The faces' own vertex stage, whose invariant positions put an edge exactly on its triangle.
    ShaderStagePair stages{
        device, slang_spv_dir + "rasterizer.vs_main.spv", slang_spv_dir + "rasterizer.fs_wire.spv"
    };

    const std::array<vk::PushConstantRange, 1> push_constants = { vk::PushConstantRange{
      kPushStages, 0, sizeof(PushConstantRasterizer) } };
    pipelineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(
                               buildPipelineLayoutCreateInfo(descriptorSetLayouts, push_constants)),
      "Failed to create the wireframe pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "wireframe layout");

    const auto attributes = vertex::getVertexInputAttributeDesc();
    pipeline =
      PipelineBuilder()
        .setShaderStages({ stages.stages().begin(), stages.stages().end() })
        .setVertexInput({ vk::VertexInputBindingDescription{ 0, sizeof(Vertex), vk::VertexInputRate::eVertex } },
          { attributes.begin(), attributes.end() })
        .setTopology(vk::PrimitiveTopology::eLineList)
        .setCullMode(vk::CullModeFlagBits::eNone)
        .setDepthCompareOp(kNearerOrLevel)
        .setDepthWrite(false)
        .setRenderingFormats({ color_format }, depth_format)
        .setDebugName("wireframe")
        .build(device->getLogicalDevice(),
          pipelineLayout,
          device->getPipelineCache(),
          "Failed to create the wireframe pipeline!");
}

void Kataglyphis::VulkanRendererInternals::WireframePass::createEdges(vk::CommandPool commandPool,
  Kataglyphis::Scene &scene)
{
    std::vector<Mesh *> meshes;
    std::size_t index_count = 0;
    for (uint32_t m = 0; m < scene.getModelCount(); ++m) {
        for (uint32_t k = 0; k < scene.getMeshCount(m); ++k) {
            // A missing one too, or the ranges would leave the flat index.
            meshes.push_back(scene.findMesh(m, k));
            index_count += indexCountOf(meshes.back());
        }
    }
    // Made even when the copy fails, or every frame would try and log it again.
    edges = std::make_shared<Edges>();
    const std::vector<uint32_t> indices = readIndicesBack(device, commandPool, meshes, index_count);
    if (indices.size() != index_count) {
        spdlog::error("The wireframe shows no edges: the scene's index buffers could not be read back.");
        return;
    }
    std::vector<uint32_t> lines;
    std::vector<EdgeRange> ranges;
    ranges.reserve(meshes.size());
    std::size_t first = 0;
    for (const Mesh *mesh : meshes) {
        const std::vector<uint32_t> own = wireframeEdges(std::span(indices).subspan(first, indexCountOf(mesh)));
        first += indexCountOf(mesh);
        ranges.push_back(EdgeRange{
          .firstIndex = static_cast<uint32_t>(lines.size()), .indexCount = static_cast<uint32_t>(own.size()) });
        lines.insert(lines.end(), own.begin(), own.end());
    }
    if (lines.empty()) { return; }
    VulkanBufferManager uploads;
    if (!uploads.createBufferAndUploadVectorOnDevice(device,
          commandPool,
          edges->indices,
          "wireframe edges",
          vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst,
          vk::MemoryPropertyFlagBits::eDeviceLocal,
          lines)) {
        spdlog::error("The wireframe shows no edges: their upload failed.");
        return;
    }
    edges->ranges = std::move(ranges);
}

auto Kataglyphis::VulkanRendererInternals::WireframePass::takeEdges() -> std::shared_ptr<Edges>
{ return std::exchange(edges, nullptr); }

void Kataglyphis::VulkanRendererInternals::WireframePass::recordCommands(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene &scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum) const
{
    if (edges == nullptr || edges->ranges.empty()) { return; }
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, descriptorSets, nullptr);
    commandBuffer.bindIndexBuffer(edges->indices.getBuffer(), 0, vk::IndexType::eUint32);
    uint32_t flat_mesh_index = 0;
    for (uint32_t m = 0; m < scene.getModelCount(); ++m) {
        const glm::mat4 model_matrix = scene.getModelMatrix(m);
        for (uint32_t k = 0; k < scene.getMeshCount(m); ++k) {
            const uint32_t object_index = flat_mesh_index++;
            Mesh *mesh = scene.findMesh(m, k);
            if (mesh == nullptr || object_index >= edges->ranges.size()) { continue; }
            const EdgeRange &range = edges->ranges[object_index];
            if (range.indexCount == 0
                || (cameraFrustum.has_value()
                    && !isVisible(*cameraFrustum, transformAABB(model_matrix, mesh->getBounds())))) {
                continue;
            }
            const PushConstantRasterizer push_constant{ model_matrix, object_index };
            commandBuffer.pushConstants(pipelineLayout, kPushStages, 0, sizeof(PushConstantRasterizer), &push_constant);
            const vk::DeviceSize offset = 0;
            commandBuffer.bindVertexBuffers(0, 1, &mesh->getVertexBuffer(), &offset);
            commandBuffer.drawIndexed(range.indexCount, 1, range.firstIndex, 0, 0);
        }
    }
}

void Kataglyphis::VulkanRendererInternals::WireframePass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    edges.reset();
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    device.reset();
}

Kataglyphis::VulkanRendererInternals::WireframePass::~WireframePass() { cleanUp(); }
