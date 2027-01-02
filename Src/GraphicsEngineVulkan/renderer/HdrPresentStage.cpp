module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/HdrPresentUniforms.hpp"
#include "vulkan_base/SwapchainChoices.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.hdr_present_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// hdr_present.slang's set 0.
constexpr uint32_t kSceneBinding = 0;
constexpr uint32_t kEditorBinding = 1;
constexpr uint32_t kUniformsBinding = 2;
}// namespace

Kataglyphis::VulkanRendererInternals::HdrPresentStage::HdrPresentStage() = default;

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format in_editor_format,
  uint32_t swapchainImages)
{
    device = in_device;
    editorFormat = in_editor_format;
    createSets(swapchainImages);
    createPipeline();
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::createSets(uint32_t swapchainImages)
{
    uniforms.resize(swapchainImages);
    for (std::size_t i = 0; i < uniforms.size(); ++i) {
        uniforms[i].create(device,
          debug::ObjectName("hdr present uniforms", i),
          sizeof(HdrPresentUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    descriptors.addBinding(kSceneBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kEditorBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "hdr present", swapchainImages)) {
        spdlog::error("Failed to create the HDR output's descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::recreateFrameResources(vk::Extent2D extent,
  vk::Format outputFormat,
  uint32_t swapchainImages)
{
    const bool shown = outputFormat == kHdrSurfaceFormat;
    // Another render scale changes none of them; what does, a swapchain recreation or F12, drained the device first.
    if (swapchainImages == uniforms.size() && shown == (scene != nullptr) && (!shown || pictureExtent == extent)) {
        return;
    }
    if (swapchainImages != uniforms.size()) {
        descriptors.cleanUp();
        uniforms.clear();
        createSets(swapchainImages);
    }
    releaseTargets();
    if (!shown) { return; }
    pictureExtent = extent;
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    scene = std::make_unique<Texture>();
    createColorAttachment(*scene, device, extent, kHdrSurfaceFormat, usage, "hdr scene");
    editor = std::make_unique<Texture>();
    createColorAttachment(*editor, device, extent, editorFormat, usage, "hdr editor");
    for (uint32_t i = 0; i < descriptors.sets().size(); ++i) {
        descriptors.writeImage(i, kSceneBinding, scene->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
        descriptors.writeImage(i, kEditorBinding, editor->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
        descriptors.writeBuffer(i, kUniformsBinding, uniforms[i].getBuffer(), sizeof(HdrPresentUniforms));
    }
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::releaseTargets()
{
    for (std::unique_ptr<Texture> *picture : { &scene, &editor }) {
        if (*picture) { (*picture)->cleanUp(); }
        picture->reset();
    }
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::createPipeline()
{
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entry; the paths resolve from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/";
    ShaderStagePair stages{
        device, slang_spv_dir + "post/post.vs_main.spv", slang_spv_dir + "hdr_present/hdr_present.fs_main.spv"
    };

    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts);
    pipelineLayout = vkCheck(
      device->getLogicalDevice().createPipelineLayout(layout_info), "Failed to create the HDR output's layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "hdr present layout");

    pipeline = PipelineBuilder()
                 .setShaderStages({ stages.stages().begin(), stages.stages().end() })
                 .setVertexInput({}, {})
                 .setCullMode(vk::CullModeFlagBits::eNone)
                 .setDepthTest(false)
                 .setDepthWrite(false)
                 .setRenderingFormats({ kHdrSurfaceFormat })
                 .setDebugName("hdr present")
                 .build(device->getLogicalDevice(),
                   pipelineLayout,
                   device->getPipelineCache(),
                   "Failed to create the HDR output's pipeline!");
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::shaderHotReload()
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    createPipeline();
}

auto Kataglyphis::VulkanRendererInternals::HdrPresentStage::sceneTarget() const -> OutputTarget
{
    return OutputTarget{ .image = scene->getImage(),
        .view = scene->getImageView(),
        .extent = pictureExtent,
        .format = kHdrSurfaceFormat,
        // The last frame's present pass read it.
        .firstWait = vk::PipelineStageFlagBits2::eFragmentShader,
        .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .drawsEditor = false };
}

// Premultiplied, as ImGui's blending leaves a picture that starts transparent; a frame without an editor keeps that.
void Kataglyphis::VulkanRendererInternals::HdrPresentStage::recordEditor(vk::CommandBuffer commandBuffer,
  const OutputTarget &surface)
{
    const OutputTarget layer{ .image = editor->getImage(),
        .view = editor->getImageView(),
        .extent = pictureExtent,
        .format = editorFormat,
        .firstWait = vk::PipelineStageFlagBits2::eFragmentShader,
        .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .drawsEditor = surface.drawsEditor,
        .outline = surface.outline };
    recordOutputTakeover(commandBuffer, layer);
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(layer.view,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eClear,
      vk::AttachmentStoreOp::eStore,
      vk::ClearColorValue(std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F }));
    commandBuffer.beginRendering(
      buildRenderingInfo(layer.extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    if (layer.drawsEditor) { recordGuiOverlay(commandBuffer, layer); }
    commandBuffer.endRendering();
    recordOutputHandover(commandBuffer, layer);
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  const OutputTarget &surface,
  float white)
{
    const HdrPresentUniforms frame_uniforms{ glm::vec4(white, 0.0F, 0.0F, 0.0F) };
    std::memcpy(uniforms[imageIndex].getMappedData(), &frame_uniforms, sizeof(HdrPresentUniforms));

    recordEditor(commandBuffer, surface);

    recordOutputTakeover(commandBuffer, surface);
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(surface.view,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eDontCare,
      vk::AttachmentStoreOp::eStore);
    commandBuffer.beginRendering(
      buildRenderingInfo(surface.extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, surface.extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, 1, &descriptors.sets()[imageIndex], 0, nullptr);
    commandBuffer.draw(3, 1, 0, 0);
    commandBuffer.endRendering();
    recordOutputHandover(commandBuffer, surface);
}

void Kataglyphis::VulkanRendererInternals::HdrPresentStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    descriptors.cleanUp();
    releaseTargets();
    uniforms.clear();

    device.reset();
}

Kataglyphis::VulkanRendererInternals::HdrPresentStage::~HdrPresentStage() { cleanUp(); }
