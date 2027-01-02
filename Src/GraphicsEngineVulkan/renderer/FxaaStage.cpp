module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "common/FrameSubmitHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/FxaaUniforms.hpp"
#include "vulkan_base/SwapchainChoices.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.fxaa_stage;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.sampler_builder;
import kataglyphis.vulkan.color_attachment;

namespace {
// fxaa.slang's set 0: the LDR frame, its sampler and the texel size, as the WebGPU layout has them.
constexpr uint32_t kFxaaFrameBinding = 0;
constexpr uint32_t kFxaaSamplerBinding = 1;
constexpr uint32_t kFxaaUniformsBinding = 2;
}// namespace

Kataglyphis::VulkanRendererInternals::FxaaStage::FxaaStage() = default;

void Kataglyphis::VulkanRendererInternals::FxaaStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format in_sdr_format,
  vk::Extent2D outputExtent,
  vk::Format outputFormat)
{
    device = in_device;
    sdrFormat = in_sdr_format;

    // Clamped: the edge walk steps past the border, which must read the border texel, not the far side.
    vk::SamplerCreateInfo sampler_info = buildSamplerCreateInfo(vk::Filter::eLinear,
      vk::SamplerAddressMode::eClampToEdge,
      0.0F,
      VK_FALSE,
      1.0F,
      vk::BorderColor::eFloatOpaqueBlack);
    sampler = vkCheck(device->getLogicalDevice().createSampler(sampler_info), "Failed to create the FXAA sampler!");
    debug::nameObject(device->getLogicalDevice(), sampler, "fxaa");
    uniformBuffer.create(device,
      "fxaa uniforms",
      sizeof(FxaaUniforms),
      vk::BufferUsageFlagBits::eUniformBuffer,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);

    createFrameResources(outputExtent, outputFormat);
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::createFrameResources(vk::Extent2D extent, vk::Format format)
{

    // One for every frame in flight: post's barrier into it waits out the last frame's FXAA read.
    intermediate = std::make_unique<Texture>();
    createColorAttachment(*intermediate,
      device,
      extent,
      format,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "fxaa intermediate");

    // The intermediate holds post's sRGB-encoded bytes, so the shader's luma needs no square root (params.z 0).
    const FxaaUniforms uniforms{ glm::vec4(1.0F / static_cast<float>(std::max(extent.width, 1U)),
      1.0F / static_cast<float>(std::max(extent.height, 1U)),
      0.0F,
      0.0F) };
    std::memcpy(uniformBuffer.getMappedData(), &uniforms, sizeof(FxaaUniforms));

    descriptors.addBinding(kFxaaFrameBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kFxaaSamplerBinding, vk::DescriptorType::eSampler, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kFxaaUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "fxaa", 1)) {
        spdlog::error("Failed to create FXAA descriptor resources!");
        return;
    }
    descriptors.writeImage(0, kFxaaFrameBinding, intermediate->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    descriptors.writeImage(0, kFxaaSamplerBinding, nullptr, vk::ImageLayout::eUndefined, sampler);
    descriptors.writeBuffer(0, kFxaaUniformsBinding, uniformBuffer.getBuffer(), sizeof(FxaaUniforms));
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::releaseFrameResources()
{
    descriptors.cleanUp();
    if (intermediate) { intermediate->cleanUp(); }
    intermediate.reset();
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::recreateFrameResources(vk::Extent2D outputExtent,
  vk::Format outputFormat)
{
    // Another render scale changes neither; what does, a swapchain recreation or F12, drained the device first.
    if (intermediate && intermediate->getVulkanImage().getImageExtent() == outputExtent
        && intermediate->getVulkanImage().getImageFormat() == outputFormat) {
        return;
    }
    releaseFrameResources();
    createFrameResources(outputExtent, outputFormat);
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::createPipelines()
{
    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts);
    pipelineLayout = vkCheck(
      device->getLogicalDevice().createPipelineLayout(layout_info), "Failed to create the FXAA pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "fxaa layout");

    pipeline = createPipeline(sdrFormat);
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::destroyPipelines()
{
    if (hdrPipeline) { device->getLogicalDevice().destroyPipeline(hdrPipeline); }
    hdrPipeline = nullptr;
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
}

vk::Pipeline Kataglyphis::VulkanRendererInternals::FxaaStage::createPipeline(vk::Format format)
{
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entry; the paths resolve from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/";
    ShaderStagePair stages{ device, slang_spv_dir + "post/post.vs_main.spv", slang_spv_dir + "fxaa/fxaa.fs_main.spv" };
    return PipelineBuilder()
      .setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setVertexInput({}, {})
      .setCullMode(vk::CullModeFlagBits::eNone)
      .setDepthTest(false)
      .setDepthWrite(false)
      .setRenderingFormats({ format })
      .setDebugName("fxaa")
      .build(
        device->getLogicalDevice(), pipelineLayout, device->getPipelineCache(), "Failed to create the FXAA pipeline!");
}

vk::Pipeline Kataglyphis::VulkanRendererInternals::FxaaStage::pipelineFor(vk::Format format)
{
    if (format != Kataglyphis::kHdrSurfaceFormat) { return pipeline; }
    if (!hdrPipeline) { hdrPipeline = createPipeline(format); }
    return hdrPipeline;
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::shaderHotReload()
{
    destroyPipelines();
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::recordCommands(vk::CommandBuffer commandBuffer,
  const OutputTarget &output)
{
    if (!ready()) {
        spdlog::error("FxaaStage::recordCommands: no set or pipeline");
        return;
    }
    const vk::Extent2D extent = output.extent;

    recordOutputTakeover(commandBuffer, output);

    const vk::RenderingAttachmentInfo color_attachment = buildRenderingAttachmentInfo(output.view,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eDontCare,
      vk::AttachmentStoreOp::eStore);
    commandBuffer.beginRendering(
      buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&color_attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipelineFor(output.format));
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, 1, &descriptors.sets()[0], 0, nullptr);
    commandBuffer.draw(3, 1, 0, 0);

    if (output.drawsEditor) { recordGuiOverlay(commandBuffer, output); }

    commandBuffer.endRendering();
    recordOutputHandover(commandBuffer, output);
}

void Kataglyphis::VulkanRendererInternals::FxaaStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    destroyPipelines();
    releaseFrameResources();
    uniformBuffer.cleanUp();
    if (sampler) {
        device->getLogicalDevice().destroySampler(sampler);
        sampler = nullptr;
    }

    device.reset();
}

Kataglyphis::VulkanRendererInternals::FxaaStage::~FxaaStage() { cleanUp(); }
