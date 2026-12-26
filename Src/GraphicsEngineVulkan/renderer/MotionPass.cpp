module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/FormatHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/SceneDepth.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/MotionUniforms.hpp"
#include "renderer/pushConstants/PushConstantMotion.hpp"
#include "scene/MeshInstances.hpp"

module kataglyphis.vulkan.motion_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.depth_attachment;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.model_rig;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.vertex;

namespace {
// motion.slang's set 0, as the WebGPU layout has it; 1 and 2 are that renderer's matrices.
constexpr uint32_t kUniformsBinding = 0;
constexpr uint32_t kSceneDepthBinding = 3;

constexpr vk::PipelineStageFlags2 kFragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::PipelineStageFlags2 kColorOutput = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::PipelineStageFlags2 kDepthTests =
  vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
}// namespace

std::vector<glm::mat4> Kataglyphis::VulkanRendererInternals::modelPlacements(const Kataglyphis::Scene &scene)
{
    std::vector<glm::mat4> placements;
    placements.reserve(scene.getModelCount());
    for (uint32_t m = 0; m < scene.getModelCount(); ++m) { placements.push_back(scene.getModelMatrix(m)); }
    return placements;
}

auto Kataglyphis::VulkanRendererInternals::collectMovedDraws(const Kataglyphis::Scene &scene,
  std::span<const glm::mat4> last,
  bool posed,
  const std::optional<FrustumPlanes> &frustum,
  const std::optional<LodView> &lod) -> std::vector<MovedDraw>
{
    std::vector<MovedDraw> draws;
    if (last.size() != scene.getModelCount()) { return draws; }
    for (uint32_t m = 0; m < scene.getModelCount(); ++m) {
        const std::shared_ptr<Model> &model = scene.get_model_list()[m];
        const glm::mat4 placed = scene.getModelMatrix(m);
        const ModelRig *rig = posed ? model->getRig() : nullptr;
        // No mesh is posed before the rig's first pose.
        const std::span<const RigPart> parts =
          rig != nullptr && !rig->getMeshPoses().empty() ? std::span(rig->getParts()) : std::span<const RigPart>{};
        if (placed == last[m] && parts.empty()) { continue; }
        for (uint32_t k = 0; k < scene.getMeshCount(m); ++k) {
            Mesh *mesh = scene.findMesh(m, k);
            const auto part = std::ranges::find_if(parts, [k](const RigPart &each) { return each.mesh == k; });
            const bool moved_by_clip = part != parts.end();
            // Glass writes no depth, so the picture shows what lies behind it as the surface.
            if (mesh == nullptr || mesh->isAlphaBlended() || mesh->isGlass() || (placed == last[m] && !moved_by_clip)) {
                continue;
            }
            const auto add = [&](const glm::mat4 &now, const glm::mat4 &before) {
                const AABB box = transformAABB(now, mesh->getOwnBounds());
                if (frustum.has_value() && !isVisible(*frustum, box)) { return; }
                draws.push_back(MovedDraw{ .mesh = mesh,
                  .vertices = mesh->getVertexBuffer(),
                  .indices = mesh->getIndexBuffer(),
                  .last = moved_by_clip ? rig->lastPositionBuffer() : mesh->getVertexBuffer(),
                  .lastOffset = moved_by_clip ? ModelRig::lastPositionOffset(*part) : 0,
                  .slice = mesh->getSlice(levelOf(lod, *mesh, now, box)),
                  .posed = moved_by_clip,
                  .model = now,
                  .lastModel = before });
            };
            const std::span<const glm::mat4> places = mesh->getInstances().places;
            if (places.empty()) { add(placed, last[m]); }
            // Only the editor moves a shared mesh, and its push constant has no room for a third matrix.
            for (const glm::mat4 &place : places) { add(placed * place, last[m] * place); }
        }
    }
    return draws;
}

Kataglyphis::VulkanRendererInternals::MotionPass::MotionPass() = default;

void Kataglyphis::VulkanRendererInternals::MotionPass::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t swapchainImages)
{
    device = in_device;
    recreateSets(swapchainImages);
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::MotionPass::recreateSets(uint32_t swapchainImages)
{
    if (swapchainImages == uniforms.size()) { return; }
    descriptors.cleanUp();
    uniforms.clear();
    uniforms.resize(swapchainImages);
    for (std::size_t i = 0; i < uniforms.size(); ++i) {
        uniforms[i].create(device,
          debug::ObjectName("motion uniforms", i),
          sizeof(MotionUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    descriptors
      .addBinding(kUniformsBinding,
        vk::DescriptorType::eUniformBuffer,
        1,
        vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment)
      .addBinding(kSceneDepthBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "motion", swapchainImages)) {
        spdlog::error("Failed to create the motion descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::MotionPass::createTargets(vk::Extent2D extent)
{
    motion = std::make_unique<Texture>();
    createColorAttachment(*motion,
      device,
      extent,
      kFormat,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "motion picture");
    depth = std::make_unique<Texture>();
    std::ignore =
      createDepthAttachment(*depth, device, extent, {}, vk::ImageAspectFlagBits::eDepth, "motion picture's depth");
}

auto Kataglyphis::VulkanRendererInternals::MotionPass::takeTargets() -> Targets
{ return Targets{ .motion = std::move(motion), .depth = std::move(depth) }; }

void Kataglyphis::VulkanRendererInternals::MotionPass::createPipelines()
{
    // The paths resolve from the repo root.
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/";
    ShaderStagePair stages{
        device, slang_spv_dir + "motion/moved_mesh.vs_main.spv", slang_spv_dir + "motion/motion.fs_main.spv"
    };

    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const std::array<vk::PushConstantRange, 1> push_constants = { vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex, 0, sizeof(PushConstantMotion) } };
    const vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts, push_constants);
    pipelineLayout = vkCheck(
      device->getLogicalDevice().createPipelineLayout(layout_info), "Failed to create the motion pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "motion layout");

    const auto build = [&](vk::DeviceSize last_stride, const char *name) {
        return PipelineBuilder()
          .setShaderStages({ stages.stages().begin(), stages.stages().end() })
          .setVertexInput({ vk::VertexInputBindingDescription{ 0, sizeof(Vertex), vk::VertexInputRate::eVertex },
                            vk::VertexInputBindingDescription{
                              1, static_cast<uint32_t>(last_stride), vk::VertexInputRate::eVertex } },
            { vk::VertexInputAttributeDescription{ 0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, position) },
              // A posed mesh's buffer holds nothing but positions, and a vertex starts with its own.
              vk::VertexInputAttributeDescription{ 1, 1, vk::Format::eR32G32B32Sfloat, 0 } })
          .setDepthCompareOp(kNearerOrLevel)
          .setDynamicCulling(true)
          .setRenderingFormats({ kFormat }, chooseDepthFormat(device->getPhysicalDevice()))
          .setDebugName(name)
          .build(device->getLogicalDevice(),
            pipelineLayout,
            device->getPipelineCache(),
            "Failed to create a motion pipeline!");
    };
    static_assert(offsetof(Vertex, position) == 0);
    placedPipeline = build(sizeof(Vertex), "motion");
    posedPipeline = build(ModelRig::kLastPositionStride, "motion of a clip");
}

void Kataglyphis::VulkanRendererInternals::MotionPass::shaderHotReload()
{
    // The two share one layout, which goes with the last.
    vk::PipelineLayout shared_elsewhere{};
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), placedPipeline, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), posedPipeline, pipelineLayout);
    createPipelines();
}

bool Kataglyphis::VulkanRendererInternals::MotionPass::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  vk::Extent2D extent,
  const MotionUniforms &frame,
  std::span<const MovedDraw> draws,
  vk::ImageView sceneDepth,
  vk::ImageLayout sceneDepthLayout)
{
    if (draws.empty()) { return false; }
    if (imageIndex >= descriptors.sets().size() || !placedPipeline || !posedPipeline) {
        spdlog::error("MotionPass::recordCommands: no set or pipeline for image {}", imageIndex);
        return false;
    }
    if (!hasTargets()) { createTargets(extent); }
    std::memcpy(uniforms[imageIndex].getMappedData(), &frame, sizeof(frame));
    descriptors.writeBuffer(imageIndex, kUniformsBinding, uniforms[imageIndex].getBuffer(), sizeof(MotionUniforms));
    descriptors.writeImage(imageIndex, kSceneDepthBinding, sceneDepth, sceneDepthLayout);

    const vk::ImageAspectFlags depth_aspect =
      depthStencilTransitionAspect(chooseDepthFormat(device->getPhysicalDevice()));
    // The last frame's resolve read the picture and its draws the depth; UNDEFINED discards both.
    const std::array<vk::ImageMemoryBarrier2, 2> to_attachments = {
        buildImageMemoryBarrier(motion->getImage(),
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eColorAttachmentOptimal,
          kFragment,
          vk::AccessFlagBits2::eNone,
          kColorOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite),
        buildImageMemoryBarrier(depth->getImage(),
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          kDepthTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          kDepthTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          depth_aspect),
    };
    recordImageBarriers(commandBuffer, to_attachments);

    const vk::RenderingAttachmentInfo color = buildRenderingAttachmentInfo(motion->getImageView(),
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eClear,
      vk::AttachmentStoreOp::eStore,
      vk::ClearValue{ vk::ClearColorValue{ std::array<float, 4>{ kUnmoved, kUnmoved, 0.0F, 0.0F } } });
    const vk::RenderingAttachmentInfo depth_attachment = buildRenderingAttachmentInfo(depth->getImageView(),
      vk::ImageLayout::eDepthStencilAttachmentOptimal,
      vk::AttachmentLoadOp::eClear,
      vk::AttachmentStoreOp::eDontCare,
      vk::ClearValue{ vk::ClearDepthStencilValue{ FAR_DEPTH, 0 } });
    commandBuffer.beginRendering(
      buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&color, 1), &depth_attachment));
    setFullExtentViewportAndScissor(commandBuffer, extent);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, 1, &descriptors.sets()[imageIndex], 0, nullptr);
    for (const MovedDraw &draw : draws) {
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, draw.posed ? posedPipeline : placedPipeline);
        const PushConstantMotion push{ .model = draw.model, .last_model = draw.lastModel };
        commandBuffer.pushConstants(pipelineLayout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(push), &push);
        setMeshCulling(commandBuffer, draw.mesh, modelFrontFace(draw.model));
        const std::array<vk::Buffer, 2> buffers = { draw.vertices, draw.last };
        const std::array<vk::DeviceSize, 2> offsets = { 0, draw.lastOffset };
        commandBuffer.bindVertexBuffers(0, buffers, offsets);
        commandBuffer.bindIndexBuffer(draw.indices, 0, vk::IndexType::eUint32);
        commandBuffer.drawIndexed(draw.slice.indexCount, 1, draw.slice.firstIndex, 0, 0);
    }
    commandBuffer.endRendering();

    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(motion->getImage(),
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        kColorOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        kFragment,
        vk::AccessFlagBits2::eShaderSampledRead));
    return true;
}

void Kataglyphis::VulkanRendererInternals::MotionPass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    vk::PipelineLayout shared_elsewhere{};
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), placedPipeline, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), posedPipeline, pipelineLayout);
    descriptors.cleanUp();
    uniforms.clear();
    std::ignore = takeTargets();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::MotionPass::~MotionPass() { cleanUp(); }
