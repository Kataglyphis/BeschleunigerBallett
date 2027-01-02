module;

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/PartOutline.hpp"
#include "renderer/pushConstants/PushConstantShadow.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

module kataglyphis.vulkan.outline_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.cascaded_shadow_map;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// outline.slang's set 0, as the WebGPU layout has it.
constexpr uint32_t kUniformsBinding = 0;
constexpr uint32_t kSilhouetteBinding = 1;
// How much of each pixel the part covers; every device blends and multisamples these.
constexpr vk::Format kSilhouetteFormat = vk::Format::eR8Unorm;
constexpr vk::SampleCountFlagBits kSamples = vk::SampleCountFlagBits::e4;
constexpr vk::ShaderStageFlags kPushStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
}// namespace

Kataglyphis::VulkanRendererInternals::OutlinePass::OutlinePass() = default;

void Kataglyphis::VulkanRendererInternals::OutlinePass::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format lineFormat,
  std::span<const vk::DescriptorSetLayout> materialLayouts,
  uint32_t imageCount)
{
    device = in_device;
    line_format = lineFormat;
    material_layouts.assign(materialLayouts.begin(), materialLayouts.end());
    createSets(imageCount);
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::createSets(uint32_t imageCount)
{
    descriptors.cleanUp();
    uniforms.clear();
    uniforms.resize(imageCount);
    for (uint32_t i = 0; i < imageCount; ++i) {
        uniforms[i].create(device,
          debug::ObjectName("outline uniforms", i),
          sizeof(OutlineUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    descriptors.addBinding(kUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kSilhouetteBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "outline", imageCount)) {
        spdlog::error("Failed to create the outline's descriptor sets!");
        return;
    }
    for (uint32_t i = 0; i < imageCount; ++i) {
        descriptors.writeBuffer(i, kUniformsBinding, uniforms[i].getBuffer(), sizeof(OutlineUniforms));
    }
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::recreateFrameResources(uint32_t imageCount)
{
    if (imageCount != uniforms.size()) { createSets(imageCount); }
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::shaderHotReload(
  std::span<const vk::DescriptorSetLayout> materialLayouts)
{
    material_layouts.assign(materialLayouts.begin(), materialLayouts.end());
    destroyPipelines();
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::destroyPipelines()
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), silhouettePipeline, silhouetteLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), linePipeline, lineLayout);
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::createPipelines()
{
    // Relative paths: the engine runs from the repo root.
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/";
    const std::string silhouette = slang_spv_dir + "rasterizer/shadows/";
    const std::array<vk::PushConstantRange, 1> push_constants = { vk::PushConstantRange{
      kPushStages, 0, sizeof(ShadowPushConstants) } };
    silhouetteLayout = vkCheck(
      device->getLogicalDevice().createPipelineLayout(buildPipelineLayoutCreateInfo(material_layouts, push_constants)),
      "Failed to create the silhouette's pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), silhouetteLayout, "silhouette layout");
    ShaderStagePair silhouette_stages{ device,
        silhouette + "shadow_map.silhouette_vs_main.spv",
        materialShaderPath(silhouette + "shadow_map.silhouette_fs_main.spv", device->materialTextureIndexing()) };
    const ShadowCasterVertexInput vertex_input = shadowCasterVertexInput();
    // Both sides of the part and no depth: what stands before it hides none of it.
    silhouettePipeline =
      PipelineBuilder()
        .setShaderStages({ silhouette_stages.stages().begin(), silhouette_stages.stages().end() })
        .setVertexInput({ vertex_input.binding }, { vertex_input.attributes.begin(), vertex_input.attributes.end() })
        .setCullMode(vk::CullModeFlagBits::eNone)
        .setDepthTest(false)
        .setDepthWrite(false)
        .setSampleCount(kSamples)
        .setRenderingFormats({ kSilhouetteFormat })
        .setDebugName("silhouette")
        .build(device->getLogicalDevice(),
          silhouetteLayout,
          device->getPipelineCache(),
          "Failed to create the silhouette's pipeline!");

    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    lineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(buildPipelineLayoutCreateInfo(layouts)),
      "Failed to create the outline's pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), lineLayout, "outline layout");
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entry.
    ShaderStagePair line_stages{
        device, slang_spv_dir + "post/post.vs_main.spv", slang_spv_dir + "outline/outline.fs_main.spv"
    };
    linePipeline = PipelineBuilder()
                     .setShaderStages({ line_stages.stages().begin(), line_stages.stages().end() })
                     .setVertexInput({}, {})
                     .setCullMode(vk::CullModeFlagBits::eNone)
                     .setDepthTest(false)
                     .setDepthWrite(false)
                     // An HDR surface's editor picture starts empty and keeps the coverage.
                     .setPremultipliedOver(true)
                     .setCoverageAccumulation(true)
                     .setRenderingFormats({ line_format })
                     .setDebugName("outline")
                     .build(device->getLogicalDevice(),
                       lineLayout,
                       device->getPipelineCache(),
                       "Failed to create the outline's pipeline!");
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::createPictures(vk::Extent2D extent)
{
    pictures.samples = std::make_unique<Texture>();
    createColorAttachment(*pictures.samples,
      device,
      extent,
      kSilhouetteFormat,
      vk::ImageUsageFlagBits::eColorAttachment,
      "silhouette samples",
      kSamples);
    pictures.resolved = std::make_unique<Texture>();
    createColorAttachment(*pictures.resolved,
      device,
      extent,
      kSilhouetteFormat,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "silhouette");
}

auto Kataglyphis::VulkanRendererInternals::OutlinePass::takePictures() -> Pictures
{ return std::exchange(pictures, Pictures{}); }

void Kataglyphis::VulkanRendererInternals::OutlinePass::recordSilhouette(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  std::span<const vk::DescriptorSet> materialSets,
  const Part &part,
  vk::Extent2D extent)
{
    if (part.mesh == nullptr || imageIndex >= descriptors.sets().size()) { return; }
    if (!linePipeline) { createPipelines(); }
    if (!hasPictures()) { createPictures(extent); }

    const OutlineUniforms frame_uniforms{ .color = part.color, .params = glm::vec4(part.width, 0.0F, 0.0F, 0.0F) };
    std::memcpy(uniforms[imageIndex].getMappedData(), &frame_uniforms, sizeof(OutlineUniforms));
    // The GPU is done with this image's last frame, so its set is free.
    descriptors.writeImage(
      imageIndex, kSilhouetteBinding, pictures.resolved->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);

    constexpr vk::AccessFlags2 drawn_access =
      vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
    // UNDEFINED: the pass clears both. The samples wait for the last frame's resolve, the resolved picture for its line.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(pictures.samples->getImage(),
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        drawn_access));
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(pictures.resolved->getImage(),
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eNone,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        drawn_access));

    const vk::RenderingAttachmentInfo attachment = buildResolvingAttachmentInfo(pictures.samples->getImageView(),
      pictures.resolved->getImageView(),
      vk::ClearColorValue(std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F }));
    commandBuffer.beginRendering(
      buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    commandBuffer.setViewport(0, fullExtentViewport(extent));
    commandBuffer.setScissor(0, part.pixels);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, silhouettePipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, silhouetteLayout, 0, materialSets, nullptr);
    bindDrawTextures(commandBuffer, silhouetteLayout, part.mesh);
    const ShadowPushConstants push{ .model = part.viewProjection * part.place, .cascadeIndex = part.objectIndex };
    commandBuffer.pushConstants(silhouetteLayout, kPushStages, 0, sizeof(ShadowPushConstants), &push);
    const MeshSlice slice = part.mesh->getSlice(
      levelOf(part.lod, *part.mesh, part.place, transformAABB(part.place, part.mesh->getOwnBounds())));
    const vk::DeviceSize offset = 0;
    commandBuffer.bindVertexBuffers(0, 1, &part.mesh->getVertexBuffer(), &offset);
    commandBuffer.bindIndexBuffer(part.mesh->getIndexBuffer(), 0, vk::IndexType::eUint32);
    commandBuffer.drawIndexed(slice.indexCount, 1, slice.firstIndex, 0, 0);
    commandBuffer.endRendering();

    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(pictures.resolved->getImage(),
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead));
    drawn = OutlineDraw{
        .pipeline = linePipeline, .layout = lineLayout, .set = descriptors.sets()[imageIndex], .pixels = part.pixels
    };
}

void Kataglyphis::VulkanRendererInternals::OutlinePass::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    destroyPipelines();
    pictures = Pictures{};
    descriptors.cleanUp();
    uniforms.clear();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::OutlinePass::~OutlinePass() { cleanUp(); }
