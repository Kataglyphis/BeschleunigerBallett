module;

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/SceneDepth.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/DebugLines.hpp"

module kataglyphis.vulkan.debug_line_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;

namespace {
using Kataglyphis::VulkanRendererInternals::DebugLineEnd;

// debug_lines.slang's set 0, which its fs_traced alone reads.
constexpr std::uint32_t kTracedDepthBinding = 0;
// Relative path: the engine runs from the repo root.
constexpr const char *kLineShaders = "Resources/ShadersSlang/build/spirv/debug_lines/debug_lines.";

std::vector<vk::VertexInputBindingDescription> endBindings()
{ return { vk::VertexInputBindingDescription{ 0, sizeof(DebugLineEnd), vk::VertexInputRate::eVertex } }; }

std::vector<vk::VertexInputAttributeDescription> endAttributes()
{
    return { vk::VertexInputAttributeDescription{ 0, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(DebugLineEnd, clip) },
        vk::VertexInputAttributeDescription{ 1, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(DebugLineEnd, light) } };
}
}// namespace

Kataglyphis::VulkanRendererInternals::DebugLinePass::DebugLinePass() = default;

void Kataglyphis::VulkanRendererInternals::DebugLinePass::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format colorFormat,
  vk::Format depthFormat,
  std::uint32_t imageCount)
{
    device = in_device;
    color_format = colorFormat;
    depth_format = depthFormat;
    createTracedSets(imageCount);
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::createTracedSets(std::uint32_t imageCount)
{
    tracedSets.cleanUp();
    tracedSets.addBinding(
      kTracedDepthBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);
    if (!tracedSets.create(device, "traced debug lines", imageCount)) {
        spdlog::error("Failed to create the descriptor sets of the debug lines over a trace!");
    }
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::recreateFrameResources(std::uint32_t imageCount)
{
    if (imageCount != tracedSets.sets().size()) { createTracedSets(imageCount); }
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::shaderHotReload() { destroyPipelines(); }

void Kataglyphis::VulkanRendererInternals::DebugLinePass::destroyPipelines()
{
    for (Pipelines *pipelines : { &singleSampled, &multisampled }) {
        if (pipelines->before) { device->getLogicalDevice().destroyPipeline(pipelines->before); }
        if (pipelines->behind) { device->getLogicalDevice().destroyPipeline(pipelines->behind); }
        *pipelines = {};
    }
    if (pipelineLayout) { device->getLogicalDevice().destroyPipelineLayout(pipelineLayout); }
    pipelineLayout = nullptr;
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), traced, tracedLayout);
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::ensurePipelines(Pipelines &pipelines,
  vk::SampleCountFlagBits samples)
{
    if (pipelines.before) { return; }
    if (!pipelineLayout) {
        // The ends come in clip space, so the shader binds nothing.
        pipelineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(buildPipelineLayoutCreateInfo({})),
          "Failed to create the debug lines' pipeline layout!");
        debug::nameObject(device->getLogicalDevice(), pipelineLayout, "debug lines layout");
    }
    pipelines = Pipelines{ .before = createPipeline(samples, false), .behind = createPipeline(samples, true) };
}

auto Kataglyphis::VulkanRendererInternals::DebugLinePass::createPipeline(vk::SampleCountFlagBits samples,
  bool behind) const -> vk::Pipeline
{
    const std::string shaders = kLineShaders;
    ShaderStagePair stages{ device, shaders + "vs_main.spv", shaders + (behind ? "fs_behind.spv" : "fs_main.spv") };
    return PipelineBuilder()
      .setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setVertexInput(endBindings(), endAttributes())
      .setTopology(vk::PrimitiveTopology::eLineList)
      .setCullMode(vk::CullModeFlagBits::eNone)
      .setDepthCompareOp(behind ? vk::CompareOp::eLess : kNearerOrLevel)
      .setDepthWrite(false)
      .setAlphaBlending(behind)
      .setCoverageAccumulation(behind)
      .setSampleCount(samples)
      .setRenderingFormats({ color_format }, depth_format)
      .setDebugName(behind ? "debug lines behind" : "debug lines")
      .build(device->getLogicalDevice(),
        pipelineLayout,
        device->getPipelineCache(),
        "Failed to create the debug lines' pipeline!");
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::createTracedPipeline()
{
    const std::array<vk::DescriptorSetLayout, 1> layouts = { tracedSets.getLayout() };
    tracedLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(buildPipelineLayoutCreateInfo(layouts)),
      "Failed to create the pipeline layout of the debug lines over a trace!");
    debug::nameObject(device->getLogicalDevice(), tracedLayout, "traced debug lines layout");
    const std::string shaders = kLineShaders;
    ShaderStagePair stages{ device, shaders + "vs_main.spv", shaders + "fs_traced.spv" };
    // The shader compares the depth: whole lines have an alpha of 1, and those behind the scene are blended.
    traced = PipelineBuilder()
               .setShaderStages({ stages.stages().begin(), stages.stages().end() })
               .setVertexInput(endBindings(), endAttributes())
               .setTopology(vk::PrimitiveTopology::eLineList)
               .setCullMode(vk::CullModeFlagBits::eNone)
               .setDepthTest(false)
               .setDepthWrite(false)
               .setAlphaBlending(true)
               .setCoverageAccumulation(true)
               .setRenderingFormats({ color_format })
               .setDebugName("traced debug lines")
               .build(device->getLogicalDevice(),
                 tracedLayout,
                 device->getPipelineCache(),
                 "Failed to create the pipeline of the debug lines over a trace!");
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::setLines(std::uint32_t imageIndex,
  std::span<const DebugLineEnd> ends)
{
    if (imageIndex >= frames.size()) {
        if (ends.empty()) { return; }
        frames.resize(std::size_t{ imageIndex } + 1);
    }
    FrameLines &frame = frames[imageIndex];
    frame.count = 0;
    if (ends.empty()) { return; }
    if (ends.size() > frame.capacity) {
        frame.capacity = 0;
        const std::size_t room = std::bit_ceil(ends.size());
        // Without the memory the picture goes without its lines.
        if (!frame.ends.tryCreate(device,
              debug::ObjectName("debug lines", imageIndex),
              room * sizeof(DebugLineEnd),
              vk::BufferUsageFlagBits::eVertexBuffer,
              vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent)) {
            return;
        }
        frame.capacity = room;
    }
    std::memcpy(frame.ends.getMappedData(), ends.data(), ends.size_bytes());
    frame.count = ends.size();
}

std::size_t Kataglyphis::VulkanRendererInternals::DebugLinePass::lineCount(std::uint32_t imageIndex) const
{ return imageIndex < frames.size() ? frames[imageIndex].count / 2 : 0; }

void Kataglyphis::VulkanRendererInternals::DebugLinePass::recordCommands(vk::CommandBuffer commandBuffer,
  std::uint32_t imageIndex,
  vk::SampleCountFlagBits samples)
{
    if (lineCount(imageIndex) == 0) { return; }
    Pipelines &pipelines = samples == vk::SampleCountFlagBits::e1 ? singleSampled : multisampled;
    ensurePipelines(pipelines, samples);
    const FrameLines &frame = frames[imageIndex];
    const vk::DeviceSize offset = 0;
    commandBuffer.bindVertexBuffers(0, 1, &frame.ends.getBuffer(), &offset);
    for (const vk::Pipeline pipeline : { pipelines.behind, pipelines.before }) {
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        commandBuffer.draw(static_cast<std::uint32_t>(frame.count), 1, 0, 0);
    }
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::recordOverTrace(vk::CommandBuffer commandBuffer,
  std::uint32_t imageIndex,
  vk::Image picture,
  vk::ImageView pictureView,
  vk::ImageView depth,
  vk::Extent2D extent)
{
    if (lineCount(imageIndex) == 0 || imageIndex >= tracedSets.sets().size()) { return; }
    if (!traced) { createTracedPipeline(); }
    tracedSets.writeImage(imageIndex, kTracedDepthBinding, depth, vk::ImageLayout::eGeneral);

    constexpr vk::PipelineStageFlags2 readers =
      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;
    // The trace's own barrier made its writes visible to the readers, so this one follows them.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(picture,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal,
        readers,
        vk::AccessFlagBits2::eNone,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite));
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(pictureView,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eLoad,
      vk::AttachmentStoreOp::eStore);
    commandBuffer.beginRendering(
      buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, traced);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, tracedLayout, 0, 1, &tracedSets.sets()[imageIndex], 0, nullptr);
    const FrameLines &frame = frames[imageIndex];
    const vk::DeviceSize offset = 0;
    commandBuffer.bindVertexBuffers(0, 1, &frame.ends.getBuffer(), &offset);
    commandBuffer.draw(static_cast<std::uint32_t>(frame.count), 1, 0, 0);
    commandBuffer.endRendering();
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(picture,
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        readers,
        vk::AccessFlagBits2::eShaderSampledRead));
}

void Kataglyphis::VulkanRendererInternals::DebugLinePass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    frames.clear();
    destroyPipelines();
    tracedSets.cleanUp();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::DebugLinePass::~DebugLinePass() { cleanUp(); }
