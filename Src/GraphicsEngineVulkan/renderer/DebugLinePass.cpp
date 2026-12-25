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

#include <vulkan/vulkan.hpp>

#include "common/PipelineLayoutHelper.hpp"
#include "common/SceneDepth.hpp"
#include "common/Utilities.hpp"
#include "renderer/DebugLines.hpp"

module kataglyphis.vulkan.debug_line_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;

Kataglyphis::VulkanRendererInternals::DebugLinePass::DebugLinePass() = default;

void Kataglyphis::VulkanRendererInternals::DebugLinePass::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format colorFormat,
  vk::Format depthFormat)
{
    device = in_device;
    color_format = colorFormat;
    depth_format = depthFormat;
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
    // Relative path: the engine runs from the repo root.
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/debug_lines/";
    ShaderStagePair stages{ device,
        slang_spv_dir + "debug_lines.vs_main.spv",
        slang_spv_dir + (behind ? "debug_lines.fs_behind.spv" : "debug_lines.fs_main.spv") };
    return PipelineBuilder()
      .setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setVertexInput({ vk::VertexInputBindingDescription{ 0, sizeof(DebugLineEnd), vk::VertexInputRate::eVertex } },
        { vk::VertexInputAttributeDescription{ 0, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(DebugLineEnd, clip) },
          vk::VertexInputAttributeDescription{ 1, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(DebugLineEnd, light) } })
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

void Kataglyphis::VulkanRendererInternals::DebugLinePass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    frames.clear();
    destroyPipelines();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::DebugLinePass::~DebugLinePass() { cleanUp(); }
