module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "common/FormatHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.scene_behind_stage;

import kataglyphis.vulkan.bloom_stage;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.depth_attachment;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.sampler_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// scene_behind.slang's set 0, as the WebGPU layout has it.
constexpr uint32_t kSourceBinding = 0;
constexpr uint32_t kSamplerBinding = 1;
constexpr uint32_t kDepthBinding = 2;
// Down from a side of 65535, past every device's maxImageDimension2D.
constexpr uint32_t kMaxLevels = 16;

constexpr vk::PipelineStageFlags2 kFragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::PipelineStageFlags2 kColorOutput = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::PipelineStageFlags2 kDepthTests =
  vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
constexpr vk::PipelineStageFlags2 kCopy = vk::PipelineStageFlagBits2::eCopy;
constexpr vk::AccessFlags2 kColorWrite = vk::AccessFlagBits2::eColorAttachmentWrite;
constexpr vk::AccessFlags2 kSampledRead = vk::AccessFlagBits2::eShaderSampledRead;

vk::Extent2D levelExtent(vk::Extent2D finest, uint32_t level)
{ return { std::max(finest.width >> level, 1U), std::max(finest.height >> level, 1U) }; }
}// namespace

Kataglyphis::VulkanRendererInternals::SceneBehindStage::SceneBehindStage() = default;

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool commandPool,
  uint32_t in_imageCount)
{
    device = in_device;

    nothing = std::make_unique<Texture>();
    createColorAttachment(*nothing,
      device,
      vk::Extent2D{ 1, 1 },
      kFormat,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
      "nothing behind glass");
    const std::array<vk::Image, 1> black = { nothing->getImage() };
    clearToShaderRead(
      device, commandPool, black, vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } });

    // Within a level and between two; the edge clamps.
    const vk::SamplerCreateInfo sampler_info = buildSamplerCreateInfo(vk::Filter::eLinear,
      vk::SamplerAddressMode::eClampToEdge,
      static_cast<float>(kMaxLevels),
      VK_FALSE,
      1.0F,
      vk::BorderColor::eFloatOpaqueBlack);
    sampler = vkCheck(
      device->getLogicalDevice().createSampler(sampler_info), "Failed to create the sampler of the scene behind!");
    debug::nameObject(device->getLogicalDevice(), sampler, "scene behind");

    createSets(in_imageCount);
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::createTargets(vk::Extent2D sceneExtent)
{
    const auto levels = static_cast<uint32_t>(std::bit_width(std::max({ sceneExtent.width, sceneExtent.height, 1U })));
    std::ignore = takeTargets();
    targets.extent = sceneExtent;
    targets.picture = std::make_unique<Texture>();
    targets.picture->createImage(device,
      "scene behind",
      sceneExtent.width,
      sceneExtent.height,
      levels,
      kFormat,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    targets.picture->createImageView(
      device, kFormat, vk::ImageAspectFlagBits::eColor, levels);// COLOR_ATTACHMENT_CHAIN_OK: scene-behind-mip-chain
    const vk::Device logical = device->getLogicalDevice();
    for (uint32_t level = 0; level < levels; ++level) {
        const vk::ImageViewCreateInfo info{ {},
            targets.picture->getImage(),
            vk::ImageViewType::e2D,
            kFormat,
            vk::ComponentMapping{},
            vk::ImageSubresourceRange{ vk::ImageAspectFlagBits::eColor, level, 1, 0, 1 } };
        targets.levels.push_back(
          vkCheck(logical.createImageViewUnique(info), "Failed to create a level's view of the scene behind!"));
        debug::nameObject(logical, *targets.levels.back(), "scene behind level");
    }
    targets.depth = std::make_unique<Texture>();
    std::ignore = createDepthAttachment(*targets.depth,
      device,
      sceneExtent,
      vk::ImageUsageFlagBits::eTransferDst,
      vk::ImageAspectFlagBits::eDepth,
      "glass depth");
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::createSets(uint32_t in_imageCount)
{
    imageCount = in_imageCount;
    descriptors.cleanUp();
    descriptors.addBinding(kSourceBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kSamplerBinding, vk::DescriptorType::eSampler, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kDepthBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "scene behind", kMaxLevels * imageCount)) {
        spdlog::error("Failed to create the descriptor resources of the scene behind glass!");
        return;
    }
    for (uint32_t set = 0; set < kMaxLevels * imageCount; ++set) {
        descriptors.writeImage(set, kSamplerBinding, nullptr, vk::ImageLayout::eUndefined, sampler);
    }
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D sceneExtent,
  uint32_t in_imageCount)
{
    if (in_imageCount != imageCount) { createSets(in_imageCount); }
    if (!hasTargets()) { return; }
    retireInto(retire, takeTargets());
    createTargets(sceneExtent);
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::createPipelines()
{
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entries; the paths resolve from the repo root.
    const std::string spv_dir = "Resources/ShadersSlang/build/spirv/";
    const std::string vertex = spv_dir + "post/post.vs_main.spv";

    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts);
    pipelineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(layout_info),
      "Failed to create the pipeline layout of the scene behind glass!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "scene behind layout");

    const auto build = [&](const char *entry, const char *name) {
        ShaderStagePair stages{ device, vertex, spv_dir + "scene_behind/scene_behind." + entry + ".spv" };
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
            "Failed to create a pipeline of the scene behind glass!");
    };
    copyPipeline = build("fs_copy", "scene behind copy");
    halfPipeline = build("fs_half", "scene behind half");
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::destroyPipelines()
{
    // The two share one layout, which goes with the last.
    vk::PipelineLayout shared_elsewhere{};
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, copyPipeline, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(logical, halfPipeline, pipelineLayout);
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::shaderHotReload()
{
    destroyPipelines();
    createPipelines();
}

bool Kataglyphis::VulkanRendererInternals::SceneBehindStage::ready() const
{
    return hasTargets() && targets.levels.size() <= kMaxLevels && descriptors.sets().size() >= kMaxLevels * imageCount
           && frameImage < imageCount && static_cast<bool>(copyPipeline) && static_cast<bool>(halfPipeline);
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::beginFrame(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex)
{
    frameImage = imageIndex;
    if (!hasTargets()) { return; }
    // UNDEFINED: the frame draws every level before its glass reads one; frames in flight share them.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(targets.picture->getImage(),
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        kFragment | kColorOutput,
        kColorWrite,
        kFragment,
        kSampledRead,
        vk::ImageAspectFlagBits::eColor,
        0,
        static_cast<uint32_t>(targets.levels.size())));
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::recordDepthCopy(vk::CommandBuffer commandBuffer,
  vk::Image depth) const
{
    const vk::ImageAspectFlags aspect = depthStencilTransitionAspect(targets.depth->getVulkanImage().getImageFormat());
    const std::array<vk::ImageMemoryBarrier2, 2> to_copy = {
        buildImageMemoryBarrier(depth,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::ImageLayout::eTransferSrcOptimal,
          kFragment | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eNone,
          kCopy,
          vk::AccessFlagBits2::eTransferRead,
          aspect),
        // The last frame's glass tested against it.
        buildImageMemoryBarrier(targets.depth->getImage(),
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eTransferDstOptimal,
          kDepthTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          kCopy,
          vk::AccessFlagBits2::eTransferWrite,
          aspect),
    };
    recordImageBarriers(commandBuffer, to_copy);
    const vk::ImageSubresourceLayers layers{ aspect, 0, 0, 1 };
    const vk::ImageCopy whole{
        layers, vk::Offset3D{}, layers, vk::Offset3D{}, vk::Extent3D{ targets.extent.width, targets.extent.height, 1 }
    };
    commandBuffer.copyImage(depth,
      vk::ImageLayout::eTransferSrcOptimal,
      targets.depth->getImage(),
      vk::ImageLayout::eTransferDstOptimal,
      1,
      &whole);
    const std::array<vk::ImageMemoryBarrier2, 2> from_copy = {
        buildImageMemoryBarrier(depth,
          vk::ImageLayout::eTransferSrcOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          kCopy,
          vk::AccessFlagBits2::eNone,
          kFragment | vk::PipelineStageFlagBits2::eComputeShader,
          kSampledRead,
          aspect),
        buildImageMemoryBarrier(targets.depth->getImage(),
          vk::ImageLayout::eTransferDstOptimal,
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          kCopy,
          vk::AccessFlagBits2::eTransferWrite,
          kDepthTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          aspect),
    };
    recordImageBarriers(commandBuffer, from_copy);
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::recordLevel(vk::CommandBuffer commandBuffer,
  uint32_t level) const
{
    const vk::Image image = targets.picture->getImage();
    const auto turn = [&](vk::ImageLayout from,
                        vk::ImageLayout to,
                        vk::PipelineStageFlags2 before,
                        vk::AccessFlags2 written,
                        vk::PipelineStageFlags2 after,
                        vk::AccessFlags2 used) {
        recordImageBarrier(commandBuffer,
          buildImageMemoryBarrier(
            image, from, to, before, written, after, used, vk::ImageAspectFlagBits::eColor, level, 1));
    };
    turn(vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::ImageLayout::eColorAttachmentOptimal,
      kFragment,
      vk::AccessFlagBits2::eNone,
      kColorOutput,
      kColorWrite);

    const vk::Extent2D extent = levelExtent(targets.extent, level);
    // eDontCare: the triangle writes every texel.
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(
      *targets.levels[level], vk::ImageLayout::eColorAttachmentOptimal, vk::AttachmentLoadOp::eDontCare);
    commandBuffer.beginRendering(
      buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, level == 0 ? copyPipeline : halfPipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
      pipelineLayout,
      0,
      1,
      &descriptors.sets()[std::size_t{ frameImage } * kMaxLevels + level],
      0,
      nullptr);
    commandBuffer.draw(3, 1, 0, 0);
    commandBuffer.endRendering();

    turn(vk::ImageLayout::eColorAttachmentOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      kColorOutput,
      kColorWrite,
      kFragment,
      kSampledRead);
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::recordCommands(vk::CommandBuffer commandBuffer,
  Kataglyphis::Texture &colour,
  Kataglyphis::Texture &depth)
{
    if (!ready()) {
        spdlog::error("SceneBehindStage::recordCommands: no targets, set or pipeline for image {}", frameImage);
        return;
    }
    debug::ScopedCmdLabel const label(commandBuffer, "scene behind glass", { 0.55F, 0.80F, 0.85F, 1.0F });
    recordDepthCopy(commandBuffer, depth.getImage());

    const uint32_t first = frameImage * kMaxLevels;
    descriptors.writeImage(first, kSourceBinding, colour.getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    descriptors.writeImage(first, kDepthBinding, depth.getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    const auto levels = static_cast<uint32_t>(targets.levels.size());
    // The depth's binding stays empty past the finest level, whose pipeline alone reads it.
    for (uint32_t level = 1; level < levels; ++level) {
        descriptors.writeImage(
          first + level, kSourceBinding, *targets.levels[level - 1], vk::ImageLayout::eShaderReadOnlyOptimal);
    }

    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(colour.getImage(),
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        kColorOutput,
        kColorWrite,
        kFragment,
        kSampledRead));
    for (uint32_t level = 0; level < levels; ++level) { recordLevel(commandBuffer, level); }
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(colour.getImage(),
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal,
        kFragment,
        vk::AccessFlagBits2::eNone,
        kColorOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | kColorWrite));
}

void Kataglyphis::VulkanRendererInternals::SceneBehindStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    destroyPipelines();
    descriptors.cleanUp();
    std::ignore = takeTargets();
    nothing.reset();
    if (sampler) {
        device->getLogicalDevice().destroySampler(sampler);
        sampler = nullptr;
    }

    device.reset();
}

Kataglyphis::VulkanRendererInternals::SceneBehindStage::~SceneBehindStage() { cleanUp(); }
