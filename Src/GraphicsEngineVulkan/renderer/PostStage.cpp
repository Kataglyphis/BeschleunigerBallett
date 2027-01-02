module;
#include <memory>

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_core.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include "common/FormatHelper.hpp"
#include "common/FrameSubmitHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/pushConstants/PushConstantPost.hpp"

#include "common/Utilities.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include "vulkan_base/SwapchainChoices.hpp"

module kataglyphis.vulkan.post_stage;

import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.sampler_builder;

Kataglyphis::VulkanRendererInternals::PostStage::PostStage() = default;

void Kataglyphis::VulkanRendererInternals::PostStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format in_sdr_format,
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    this->device = in_device;
    this->sdr_format = in_sdr_format;

    createOffscreenTextureSampler();

    createPushConstantRange();
    createGraphicsPipeline(descriptorSetLayouts);
}

void Kataglyphis::VulkanRendererInternals::PostStage::shaderHotReload(
  std::span<const vk::DescriptorSetLayout> descriptor_set_layouts)
{
    destroyPipelines();
    createGraphicsPipeline(descriptor_set_layouts);
}

void Kataglyphis::VulkanRendererInternals::PostStage::recordCommands(vk::CommandBuffer &commandBuffer,
  const OutputTarget &output,
  std::span<const vk::DescriptorSet> descriptorSets,
  const PostFrameSettings &settings,
  Kataglyphis::Texture *fxaaInput)
{
    const vk::Extent2D extent = output.extent;
    // FXAA's intermediate, of the output's format, waits on the read of its last frame and is read again after it.
    const OutputTarget target = fxaaInput == nullptr ? output
                                                     : OutputTarget{ .image = fxaaInput->getImage(),
                                                           .view = fxaaInput->getImageView(),
                                                           .extent = output.extent,
                                                           .format = output.format,
                                                           .firstWait = vk::PipelineStageFlagBits2::eFragmentShader,
                                                           .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                                                           .drawsEditor = false };
    recordOutputTakeover(commandBuffer, target);

    // eDontCare, no clear value: the fullscreen triangle writes every pixel before the GUI draws over it.
    const vk::RenderingAttachmentInfo color_attachment = Kataglyphis::buildRenderingAttachmentInfo(target.view,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eDontCare,
      vk::AttachmentStoreOp::eStore);
    commandBuffer.beginRendering(Kataglyphis::buildRenderingInfo(
      extent, std::span<const vk::RenderingAttachmentInfo>(&color_attachment, 1), nullptr));

    setFullExtentViewportAndScissor(commandBuffer, extent);

    PushConstantPost pc_post{};
    pc_post.clouds_enabled = settings.cloudsEnabled ? 1u : 0u;
    pc_post.bloom_strength = settings.bloomStrength;
    pc_post.scene_scaled = settings.sceneScaled ? 1u : 0u;
    pc_post.tonemapper = settings.tonemapper;
    // post.slang's DISPLAY_PLAIN is 2.
    pc_post.dither = settings.plain ? 2u : (settings.dither ? 1u : 0u);
    pc_post.table_size = settings.tableSize;
    pc_post.table_strength = settings.tableStrength;
    pc_post.peak = settings.peak;
    commandBuffer.pushConstants(pipeline_layout,
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
      0,
      sizeof(PushConstantPost),
      &pc_post);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipelineFor(target.format));
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline_layout, 0, descriptorSets, nullptr);
    commandBuffer.draw(3, 1, 0, 0);

    // The GUI goes over the last pass that writes the output, FXAA's while it filters.
    if (target.drawsEditor) { recordGuiOverlay(commandBuffer, target); }

    commandBuffer.endRendering();
    recordOutputHandover(commandBuffer, target);
}

void Kataglyphis::VulkanRendererInternals::PostStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    if (offscreenTextureSampler) {
        device->getLogicalDevice().destroySampler(offscreenTextureSampler);
        offscreenTextureSampler = nullptr;
    }
    destroyPipelines();

    device.reset();
}

Kataglyphis::VulkanRendererInternals::PostStage::~PostStage() { cleanUp(); }

void Kataglyphis::VulkanRendererInternals::PostStage::createOffscreenTextureSampler()
{
    const bool aniso = device->supportsSamplerAnisotropy();

    // Clamped: a render-scaled scene is filtered up, and a repeating edge tap would blend in the opposite border.
    vk::SamplerCreateInfo sampler_create_info = buildSamplerCreateInfo(vk::Filter::eLinear,
      vk::SamplerAddressMode::eClampToEdge,
      0.0F,
      aniso,
      resolveMaxAnisotropy(aniso, device->maxSamplerAnisotropy()),
      vk::BorderColor::eFloatOpaqueBlack);

    vk::Result const result =
      device->getLogicalDevice().createSampler(&sampler_create_info, nullptr, &offscreenTextureSampler);
    vkCheck(result, "Failed to create a texture sampler!");
    debug::nameObject(device->getLogicalDevice(), offscreenTextureSampler, "post scene");
}

void Kataglyphis::VulkanRendererInternals::PostStage::createPushConstantRange()
{
    push_constant_range.stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    push_constant_range.offset = 0;
    push_constant_range.size = sizeof(PushConstantPost);
}

void Kataglyphis::VulkanRendererInternals::PostStage::createGraphicsPipeline(
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    const std::array<vk::PushConstantRange, 1> push_constant_ranges = { push_constant_range };
    vk::PipelineLayoutCreateInfo pipeline_layout_create_info =
      buildPipelineLayoutCreateInfo(descriptorSetLayouts, push_constant_ranges);

    pipeline_layout = vkCheck(device->getLogicalDevice().createPipelineLayout(pipeline_layout_create_info),
      "Failed to create pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipeline_layout, "post layout");

    graphics_pipeline = createPipeline(sdr_format);
}

void Kataglyphis::VulkanRendererInternals::PostStage::destroyPipelines()
{
    if (hdr_pipeline) { device->getLogicalDevice().destroyPipeline(hdr_pipeline); }
    hdr_pipeline = nullptr;
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), graphics_pipeline, pipeline_layout);
}

vk::Pipeline Kataglyphis::VulkanRendererInternals::PostStage::createPipeline(vk::Format format)
{
    // Relative path: the engine runs from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/post/";
    ShaderStagePair stages{ device, slang_spv_dir + "post.vs_main.spv", slang_spv_dir + "post.fs_main.spv" };

    PipelineBuilder pipeline_builder;
    return pipeline_builder.setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setCullMode(vk::CullModeFlagBits::eNone)
      .setDepthTest(false)
      .setDepthWrite(false)
      .setRenderingFormats({ format })
      .setDebugName("post")
      .build(device->getLogicalDevice(), pipeline_layout, device->getPipelineCache());
}

vk::Pipeline Kataglyphis::VulkanRendererInternals::PostStage::pipelineFor(vk::Format format)
{
    if (format != Kataglyphis::kHdrSurfaceFormat) { return graphics_pipeline; }
    if (!hdr_pipeline) { hdr_pipeline = createPipeline(format); }
    return hdr_pipeline;
}
