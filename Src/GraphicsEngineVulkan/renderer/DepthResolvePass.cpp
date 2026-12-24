module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include "common/FormatHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.depth_resolve_pass;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// depth_resolve.slang's set 0, as the WebGPU layout has it.
constexpr uint32_t kSamplesBinding = 0;

constexpr vk::PipelineStageFlags2 kDepthTests =
  vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
constexpr vk::PipelineStageFlags2 kColorOutput = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::PipelineStageFlags2 kReaders =
  vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;
}// namespace

Kataglyphis::VulkanRendererInternals::DepthResolvePass::DepthResolvePass() = default;

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format in_depth_format,
  uint32_t imageCount)
{
    device = in_device;
    depthFormat = in_depth_format;
    createSets(imageCount);
    createPipeline();
}

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::createSets(uint32_t imageCount)
{
    descriptors.cleanUp();
    descriptors.addBinding(kSamplesBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "depth resolve", imageCount)) {
        spdlog::error("Failed to create the depth resolve's descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::recreateFrameResources(uint32_t imageCount)
{
    if (imageCount != descriptors.sets().size()) { createSets(imageCount); }
}

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::createPipeline()
{
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entry; the paths resolve from the repo root.
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/";
    ShaderStagePair stages{
        device, slang_spv_dir + "post/post.vs_main.spv", slang_spv_dir + "depth_resolve/depth_resolve.fs_main.spv"
    };

    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts);
    pipelineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(layout_info),
      "Failed to create the depth resolve's pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "depth resolve layout");

    pipeline = PipelineBuilder()
                 .setShaderStages({ stages.stages().begin(), stages.stages().end() })
                 .setVertexInput({}, {})
                 .setCullMode(vk::CullModeFlagBits::eNone)
                 // Depth is written only while the test is on, so it passes always.
                 .setDepthCompareOp(vk::CompareOp::eAlways)
                 .setRenderingFormats({ kSpreadFormat }, depthFormat)
                 .setDebugName("depth resolve")
                 .build(device->getLogicalDevice(),
                   pipelineLayout,
                   device->getPipelineCache(),
                   "Failed to create the depth resolve's pipeline!");
}

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::shaderHotReload()
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    createPipeline();
}

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  vk::ImageView samples,
  vk::Extent2D extent,
  Texture &depth,
  Texture &spread)
{
    if (imageIndex >= descriptors.sets().size() || !pipeline) {
        spdlog::error("DepthResolvePass::recordCommands: no set or pipeline for image {}", imageIndex);
        return;
    }
    descriptors.writeImage(imageIndex, kSamplesBinding, samples, vk::ImageLayout::eShaderReadOnlyOptimal);
    const vk::ImageAspectFlags depth_aspect = depthStencilTransitionAspect(depthFormat);

    // The triangle writes every texel of both, once the last frame's readers are done with them.
    const std::array<vk::ImageMemoryBarrier2, 2> to_attachments = {
        buildImageMemoryBarrier(spread.getImage(),
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eColorAttachmentOptimal,
          kColorOutput | kReaders,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          kColorOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite),
        buildImageMemoryBarrier(depth.getImage(),
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          kDepthTests | kReaders,
          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          kDepthTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          depth_aspect),
    };
    recordImageBarriers(commandBuffer, to_attachments);

    const vk::RenderingAttachmentInfo spread_attachment = buildRenderingAttachmentInfo(
      spread.getImageView(), vk::ImageLayout::eColorAttachmentOptimal, vk::AttachmentLoadOp::eDontCare);
    const vk::RenderingAttachmentInfo depth_attachment = buildRenderingAttachmentInfo(
      depth.getImageView(), vk::ImageLayout::eDepthStencilAttachmentOptimal, vk::AttachmentLoadOp::eDontCare);
    commandBuffer.beginRendering(buildRenderingInfo(
      extent, std::span<const vk::RenderingAttachmentInfo>(&spread_attachment, 1), &depth_attachment));
    setFullExtentViewportAndScissor(commandBuffer, extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, 1, &descriptors.sets()[imageIndex], 0, nullptr);
    commandBuffer.draw(3, 1, 0, 0);
    commandBuffer.endRendering();

    const std::array<vk::ImageMemoryBarrier2, 2> to_sampled = {
        buildImageMemoryBarrier(spread.getImage(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          kColorOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          kReaders,
          vk::AccessFlagBits2::eShaderSampledRead),
        buildImageMemoryBarrier(depth.getImage(),
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          kDepthTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          kReaders,
          vk::AccessFlagBits2::eShaderSampledRead,
          depth_aspect),
    };
    recordImageBarriers(commandBuffer, to_sampled);
}

void Kataglyphis::VulkanRendererInternals::DepthResolvePass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    descriptors.cleanUp();

    device.reset();
}

Kataglyphis::VulkanRendererInternals::DepthResolvePass::~DepthResolvePass() { cleanUp(); }
