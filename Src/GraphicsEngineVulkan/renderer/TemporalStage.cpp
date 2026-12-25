module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/MotionUniforms.hpp"
#include "renderer/TemporalScene.hpp"
#include "renderer/TemporalUniforms.hpp"
#include "renderer/TemporalView.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.temporal_stage;

import kataglyphis.vulkan.bloom_stage;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.motion_pass;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// taa.slang's set 0, as the WebGPU layout has it.
constexpr uint32_t kSceneBinding = 0;
constexpr uint32_t kDepthBinding = 1;
constexpr uint32_t kLastBinding = 2;
constexpr uint32_t kUniformsBinding = 3;
constexpr uint32_t kExposureBinding = 4;
constexpr uint32_t kCloudBinding = 5;
constexpr uint32_t kMotionBinding = 6;
// Alone in its set 1.
constexpr uint32_t kSamplesBinding = 0;
constexpr vk::DeviceSize kExposureBytes = 2 * sizeof(float);

constexpr vk::PipelineStageFlags2 kFragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::PipelineStageFlags2 kColorOutput = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::PipelineStageFlags2 kCopy = vk::PipelineStageFlagBits2::eCopy;
constexpr vk::AccessFlags2 kColorWrite = vk::AccessFlagBits2::eColorAttachmentWrite;
constexpr vk::AccessFlags2 kSampledRead = vk::AccessFlagBits2::eShaderSampledRead;
}// namespace

Kataglyphis::VulkanRendererInternals::TemporalStage::TemporalStage() = default;

void Kataglyphis::VulkanRendererInternals::TemporalStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t swapchainImages)
{
    device = in_device;

    createSets(swapchainImages);
    createPipelines();
    motionPass.init(device, swapchainImages);
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::createSets(uint32_t swapchainImages)
{
    uniforms.resize(swapchainImages);
    for (std::size_t i = 0; i < uniforms.size(); ++i) {
        uniforms[i].create(device,
          debug::ObjectName("temporal uniforms", i),
          sizeof(TemporalUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    const vk::ShaderStageFlags fragment = vk::ShaderStageFlagBits::eFragment;
    descriptors.addBinding(kSceneBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kDepthBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kLastBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, fragment)
      .addBinding(kExposureBinding, vk::DescriptorType::eStorageBuffer, 1, fragment)
      .addBinding(kCloudBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kMotionBinding, vk::DescriptorType::eSampledImage, 1, fragment);
    sampleDescriptors.addBinding(kSamplesBinding, vk::DescriptorType::eSampledImage, 1, fragment);
    if (!descriptors.create(device, "temporal", swapchainImages)
        || !sampleDescriptors.create(device, "temporal samples", swapchainImages)) {
        spdlog::error("Failed to create the temporal descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::releaseSets()
{
    descriptors.cleanUp();
    sampleDescriptors.cleanUp();
    uniforms.clear();
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::recreateFrameResources(const RetireSink &retire,
  vk::CommandBuffer commandBuffer,
  vk::Extent2D pictureExtent,
  uint32_t swapchainImages)
{
    if (swapchainImages != uniforms.size()) {
        releaseSets();
        createSets(swapchainImages);
    }
    motionPass.recreateSets(swapchainImages);
    // Of the old scene's extent; the next frame that moves something makes its own.
    if (motionPass.motionTexture() != nullptr) { retireInto(retire, takeMotion()); }
    // Another render scale leaves the picture its size, and with it the mean.
    if (!hasTargets() || mean.extent == pictureExtent) { return; }
    retireInto(retire, std::exchange(mean.pictures, {}));
    createTargets(commandBuffer, pictureExtent);
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::createTargets(vk::CommandBuffer commandBuffer,
  vk::Extent2D pictureExtent)
{
    mean.extent = pictureExtent;
    mean.newest = 0;
    mean.scene.reset();
    // A frame opened before this keeps its sample, which its projection already drew by.
    mean.view.restart();
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled
                                      | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    for (std::unique_ptr<Texture> &picture : mean.pictures) {
        picture.reset();
        picture = std::make_unique<Texture>();
        createColorAttachment(*picture, device, pictureExtent, kFormat, usage, "temporal mean");
    }
    // The first frame binds the last mean though it reads none of it, so both start sampleable.
    const std::array<vk::Image, 2> images = { mean.pictures[0]->getImage(), mean.pictures[1]->getImage() };
    recordClearToShaderRead(
      commandBuffer, images, vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } });
}

auto Kataglyphis::VulkanRendererInternals::TemporalStage::takeMean() -> Mean { return std::exchange(mean, Mean{}); }

void Kataglyphis::VulkanRendererInternals::TemporalStage::giveMean(Mean &&taken) { mean = std::move(taken); }

glm::mat4 Kataglyphis::VulkanRendererInternals::TemporalStage::frameProjection(const glm::mat4 &view,
  const glm::mat4 &projection,
  const TemporalSizes &sizes,
  bool resolves)
{
    if (resolves) { return mean.view.begin(view, projection, sizes); }
    mean.view.skip();
    return projection;
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::createPipelines()
{
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entries; the paths resolve from the repo root.
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/";
    const std::string vertex = slang_spv_dir + "post/post.vs_main.spv";

    const std::array<vk::DescriptorSetLayout, 2> layouts = { descriptors.getLayout(), sampleDescriptors.getLayout() };
    const vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts);
    pipelineLayout = vkCheck(
      device->getLogicalDevice().createPipelineLayout(layout_info), "Failed to create the temporal pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "temporal layout");

    const auto build = [&](const std::string &fragment, const char *name) {
        ShaderStagePair stages{ device, vertex, fragment };
        return PipelineBuilder()
          .setShaderStages({ stages.stages().begin(), stages.stages().end() })
          .setVertexInput({}, {})
          .setCullMode(vk::CullModeFlagBits::eNone)
          .setDepthTest(false)
          .setDepthWrite(false)
          .setRenderingFormats({ kFormat })
          .setDebugName(name)
          .build(device->getLogicalDevice(),
            pipelineLayout,
            device->getPipelineCache(),
            "Failed to create a temporal pipeline!");
    };
    scenePipeline = build(slang_spv_dir + "taa/taa.fs_main.spv", "temporal");
    cloudedPipeline = build(slang_spv_dir + "taa/taa.fs_clouds.spv", "temporal clouds");
    samplesPipeline = build(slang_spv_dir + "taa/taa.fs_samples.spv", "temporal samples");
    cloudedSamplesPipeline = build(slang_spv_dir + "taa/taa.fs_clouds_samples.spv", "temporal clouds, samples");
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::destroyPipelines()
{
    // They share one layout, which goes with the last.
    vk::PipelineLayout shared_elsewhere{};
    const vk::Device logical = device->getLogicalDevice();
    for (vk::Pipeline *pipeline : { &scenePipeline, &samplesPipeline, &cloudedSamplesPipeline }) {
        Kataglyphis::destroyPipelineAndLayout(logical, *pipeline, shared_elsewhere);
    }
    Kataglyphis::destroyPipelineAndLayout(logical, cloudedPipeline, pipelineLayout);
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::shaderHotReload()
{
    destroyPipelines();
    createPipelines();
    // Every pass may draw the scene otherwise now.
    restart();
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::writeSet(uint32_t imageIndex,
  const TemporalPictures &pictures,
  vk::ImageView last,
  vk::ImageView motion)
{
    const vk::ImageLayout sampled = vk::ImageLayout::eShaderReadOnlyOptimal;
    descriptors.writeImage(imageIndex, kSceneBinding, pictures.sceneView, sampled);
    descriptors.writeImage(imageIndex, kDepthBinding, pictures.depthView, pictures.depthLayout);
    descriptors.writeImage(imageIndex, kLastBinding, last, sampled);
    descriptors.writeBuffer(imageIndex, kUniformsBinding, uniforms[imageIndex].getBuffer(), sizeof(TemporalUniforms));
    descriptors.writeBuffer(imageIndex, kExposureBinding, pictures.exposure, kExposureBytes);
    descriptors.writeImage(imageIndex, kCloudBinding, pictures.cloudView, pictures.cloudLayout);
    descriptors.writeImage(imageIndex, kMotionBinding, motion, sampled);
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  const TemporalPictures &pictures,
  const TemporalScene &scene,
  const TemporalMeshes &meshes)
{
    if (!ready() || imageIndex >= descriptors.sets().size() || imageIndex >= uniforms.size()) {
        spdlog::error("TemporalStage::recordCommands: no set, pipeline or pictures for image {}", imageIndex);
        return;
    }
    const bool unchanged = mean.scene == scene;
    mean.scene = scene;
    const TemporalResolve frame = mean.view.resolve(unchanged);
    TemporalUniforms values = frame.uniforms;

    // A picture without a history, or one that stands still, asks for no motion.
    std::vector<MovedDraw> moved;
    if (values.mean.x > 0.0F && !unchanged) {
        moved = collectMovedDraws(meshes.scene, mean.placements, meshes.posed, meshes.frustum, meshes.lod);
    }
    mean.placements = modelPlacements(meshes.scene);
    const MotionUniforms motion_frame{ .view_proj = meshes.viewProjection,
        .last_view_proj = frame.lastViewProjection,
        .jitter = glm::vec4(values.view.x, values.view.y, 0.0F, 0.0F) };
    const bool moves = motionPass.recordCommands(
      commandBuffer, imageIndex, pictures.sceneExtent, motion_frame, moved, pictures.depthView, pictures.depthLayout);
    values.mean.z = moves ? 1.0F : 0.0F;
    std::memcpy(uniforms[imageIndex].getMappedData(), &values, sizeof(values));

    const vk::ImageView last = mean.pictures[mean.newest]->getImageView();
    // Unread without a motion picture, but bound.
    writeSet(imageIndex, pictures, last, moves ? motionPass.motionTexture()->getImageView() : last);
    mean.newest ^= 1U;
    Texture &resolved = *mean.pictures[mean.newest];

    // The last frame read it as the mean before; UNDEFINED discards that.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(resolved.getImage(),
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eColorAttachmentOptimal,
        kFragment,
        vk::AccessFlagBits2::eNone,
        kColorOutput,
        kColorWrite));

    // eDontCare: the triangle writes every texel.
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(
      resolved.getImageView(), vk::ImageLayout::eColorAttachmentOptimal, vk::AttachmentLoadOp::eDontCare);
    commandBuffer.beginRendering(
      buildRenderingInfo(mean.extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, mean.extent);
    std::vector<vk::DescriptorSet> sets = { descriptors.sets()[imageIndex] };
    if (pictures.samplesView) {
        sampleDescriptors.writeImage(
          imageIndex, kSamplesBinding, pictures.samplesView, vk::ImageLayout::eShaderReadOnlyOptimal);
        sets.push_back(sampleDescriptors.sets()[imageIndex]);
        commandBuffer.bindPipeline(
          vk::PipelineBindPoint::eGraphics, pictures.clouded ? cloudedSamplesPipeline : samplesPipeline);
    } else {
        commandBuffer.bindPipeline(
          vk::PipelineBindPoint::eGraphics, pictures.clouded ? cloudedPipeline : scenePipeline);
    }
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, sets, nullptr);
    commandBuffer.draw(3, 1, 0, 0);
    commandBuffer.endRendering();

    // Everything after this pass reads one image, whichever of the two means is the newest.
    const std::array<vk::ImageMemoryBarrier2, 2> to_copy = {
        buildImageMemoryBarrier(resolved.getImage(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::ImageLayout::eTransferSrcOptimal,
          kColorOutput,
          kColorWrite,
          kCopy,
          vk::AccessFlagBits2::eTransferRead),
        buildImageMemoryBarrier(pictures.resolved,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::ImageLayout::eTransferDstOptimal,
          kFragment | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eNone,
          kCopy,
          vk::AccessFlagBits2::eTransferWrite),
    };
    recordImageBarriers(commandBuffer, to_copy);
    const vk::ImageSubresourceLayers whole{ vk::ImageAspectFlagBits::eColor, 0, 0, 1 };
    const vk::ImageCopy region{ whole, {}, whole, {}, vk::Extent3D{ mean.extent, 1 } };
    commandBuffer.copyImage(resolved.getImage(),
      vk::ImageLayout::eTransferSrcOptimal,
      pictures.resolved,
      vk::ImageLayout::eTransferDstOptimal,
      1,
      &region);
    const std::array<vk::ImageMemoryBarrier2, 2> to_sampled = {
        buildImageMemoryBarrier(resolved.getImage(),
          vk::ImageLayout::eTransferSrcOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          kCopy,
          vk::AccessFlagBits2::eNone,
          kFragment,
          kSampledRead),
        buildImageMemoryBarrier(pictures.resolved,
          vk::ImageLayout::eTransferDstOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          kCopy,
          vk::AccessFlagBits2::eTransferWrite,
          kFragment | vk::PipelineStageFlagBits2::eComputeShader,
          kSampledRead),
    };
    recordImageBarriers(commandBuffer, to_sampled);
}

void Kataglyphis::VulkanRendererInternals::TemporalStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    motionPass.cleanUp();
    destroyPipelines();
    releaseSets();
    mean = Mean{};
    device.reset();
}

Kataglyphis::VulkanRendererInternals::TemporalStage::~TemporalStage() { cleanUp(); }
