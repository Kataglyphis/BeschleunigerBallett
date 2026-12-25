module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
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
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/SsaoUniforms.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.ssao_stage;

import kataglyphis.vulkan.bloom_stage;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// ssao.slang's set 0, as the WebGPU layout has it.
constexpr uint32_t kDepthBinding = 0;
constexpr uint32_t kUniformsBinding = 1;
constexpr uint32_t kOcclusionBinding = 2;
// Each image's sets, one after the other.
constexpr uint32_t kOcclusionSet = 0;
constexpr uint32_t kBlurSet = 1;
constexpr uint32_t kSetsPerImage = 2;

constexpr vk::PipelineStageFlags2 kFragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::PipelineStageFlags2 kColorOutput = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::AccessFlags2 kColorWrite = vk::AccessFlagBits2::eColorAttachmentWrite;
constexpr vk::AccessFlags2 kSampledRead = vk::AccessFlagBits2::eShaderSampledRead;

// A target this pass overwrites, after the last frame's reads of it; UNDEFINED discards.
vk::ImageMemoryBarrier2 toTarget(vk::Image image)
{
    return Kataglyphis::buildImageMemoryBarrier(image,
      vk::ImageLayout::eUndefined,
      vk::ImageLayout::eColorAttachmentOptimal,
      kColorOutput | kFragment,
      kColorWrite,
      kColorOutput,
      kColorWrite);
}

// The blur, or the lit passes' fragments, sample what this pass wrote.
vk::ImageMemoryBarrier2 toSampled(vk::Image image)
{
    return Kataglyphis::buildImageMemoryBarrier(image,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      kColorOutput,
      kColorWrite,
      kFragment,
      kSampledRead);
}
}// namespace

Kataglyphis::VulkanRendererInternals::SsaoStage::SsaoStage() = default;

void Kataglyphis::VulkanRendererInternals::SsaoStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool commandPool,
  uint32_t in_imageCount)
{
    device = in_device;

    unoccluded = std::make_unique<Texture>();
    createColorAttachment(*unoccluded,
      device,
      vk::Extent2D{ 1, 1 },
      kFormat,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
      "ssao white");
    const std::array<vk::Image, 1> white = { unoccluded->getImage() };
    clearToShaderRead(
      device, commandPool, white, vk::ClearColorValue{ std::array<float, 4>{ 1.0F, 1.0F, 1.0F, 1.0F } });

    createSets(in_imageCount);
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::createTargets(vk::Extent2D sceneExtent)
{
    extent = postHalfExtent(sceneExtent);
    const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    targets.raw = std::make_unique<Texture>();
    createColorAttachment(*targets.raw, device, extent, kFormat, usage, "ssao raw");
    targets.blurred = std::make_unique<Texture>();
    createColorAttachment(*targets.blurred, device, extent, kFormat, usage, "ssao");
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::createSets(uint32_t in_imageCount)
{
    imageCount = in_imageCount;
    descriptors.cleanUp();
    uniforms.clear();
    uniforms.resize(imageCount);
    for (std::size_t i = 0; i < uniforms.size(); ++i) {
        uniforms[i].create(device,
          debug::ObjectName("ssao uniforms", i),
          sizeof(SsaoUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }

    descriptors.addBinding(kDepthBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(kOcclusionBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);
    if (!descriptors.create(device, "ssao", kSetsPerImage * imageCount)) {
        spdlog::error("Failed to create the SSAO descriptor resources!");
        return;
    }
    for (uint32_t set = 0; set < kSetsPerImage * imageCount; ++set) {
        descriptors.writeBuffer(set, kUniformsBinding, uniforms[set / kSetsPerImage].getBuffer(), sizeof(SsaoUniforms));
    }
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::writeSets(uint32_t imageIndex, vk::ImageView depthView)
{
    const uint32_t first = imageIndex * kSetsPerImage;
    for (const uint32_t set : { first + kOcclusionSet, first + kBlurSet }) {
        descriptors.writeImage(set, kDepthBinding, depthView, vk::ImageLayout::eShaderReadOnlyOptimal);
    }
    // The occlusion pass reads no occlusion, so the white texel fills its binding; the blur reads the raw one.
    descriptors.writeImage(
      first + kOcclusionSet, kOcclusionBinding, unoccluded->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    descriptors.writeImage(
      first + kBlurSet, kOcclusionBinding, targets.raw->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D sceneExtent,
  uint32_t in_imageCount)
{
    if (in_imageCount != imageCount) { createSets(in_imageCount); }
    if (!hasTargets()) { return; }
    retireInto(retire, takeTargets());
    createTargets(sceneExtent);
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::createPipelines()
{
    // Post's SV_VulkanVertexID triangle in front of OxidANT's fragment entries; the paths resolve from the repo root.
    const std::string spv_dir = "Resources/ShadersSlang/build/spirv/";
    const std::string vertex = spv_dir + "post/post.vs_main.spv";

    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const vk::PipelineLayoutCreateInfo layout_info = buildPipelineLayoutCreateInfo(layouts);
    pipelineLayout = vkCheck(
      device->getLogicalDevice().createPipelineLayout(layout_info), "Failed to create the SSAO pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipelineLayout, "ssao layout");

    const auto build = [&](const char *entry, const char *name) {
        ShaderStagePair stages{ device, vertex, spv_dir + "ssao/ssao." + entry + ".spv" };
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
            "Failed to create an SSAO pipeline!");
    };
    occlusionPipeline = build("fs_ssao", "ssao");
    blurPipeline = build("fs_blur", "ssao blur");
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::destroyPipelines()
{
    // The two share one layout, which goes with the last.
    vk::PipelineLayout shared_elsewhere{};
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, occlusionPipeline, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(logical, blurPipeline, pipelineLayout);
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::shaderHotReload()
{
    vk::PipelineLayout shared_elsewhere{};
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), occlusionPipeline, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), blurPipeline, pipelineLayout);
    createPipelines();
}

bool Kataglyphis::VulkanRendererInternals::SsaoStage::ready(uint32_t imageIndex) const
{
    return imageIndex < imageCount && descriptors.sets().size() >= kSetsPerImage * imageCount && targets.raw
           && targets.blurred && static_cast<bool>(occlusionPipeline) && static_cast<bool>(blurPipeline);
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  vk::ImageView depthView,
  const glm::mat4 &projection,
  float radius,
  const glm::vec4 &sun)
{
    if (!ready(imageIndex)) {
        spdlog::error("SsaoStage::recordCommands: no set, target or pipeline for image {}", imageIndex);
        return;
    }
    // The image's last frame is done, so nothing reads its sets or uniforms.
    writeSets(imageIndex, depthView);
    const SsaoUniforms values{ projection, glm::inverse(projection), glm::vec4(radius, 0.0F, 0.0F, 0.0F), sun };
    std::memcpy(uniforms[imageIndex].getMappedData(), &values, sizeof(values));

    const auto draw = [&](vk::Pipeline pipeline, uint32_t set, Texture &target) {
        // eDontCare: the triangle writes every texel.
        const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(
          target.getImageView(), vk::ImageLayout::eColorAttachmentOptimal, vk::AttachmentLoadOp::eDontCare);
        commandBuffer.beginRendering(
          buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
        setFullExtentViewportAndScissor(commandBuffer, extent);
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eGraphics, pipelineLayout, 0, 1, &descriptors.sets()[set], 0, nullptr);
        commandBuffer.draw(3, 1, 0, 0);
        commandBuffer.endRendering();
    };

    recordImageBarrier(commandBuffer, toTarget(targets.raw->getImage()));
    draw(occlusionPipeline, imageIndex * kSetsPerImage + kOcclusionSet, *targets.raw);

    // The blur overwrites the occlusion the last frame's lit passes sampled.
    const std::array<vk::ImageMemoryBarrier2, 2> to_blur = { toSampled(targets.raw->getImage()),
        toTarget(targets.blurred->getImage()) };
    recordImageBarriers(commandBuffer, to_blur);
    draw(blurPipeline, imageIndex * kSetsPerImage + kBlurSet, *targets.blurred);

    recordImageBarrier(commandBuffer, toSampled(targets.blurred->getImage()));
}

void Kataglyphis::VulkanRendererInternals::SsaoStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    destroyPipelines();
    descriptors.cleanUp();
    uniforms.clear();
    targets = {};
    unoccluded.reset();

    device.reset();
}

Kataglyphis::VulkanRendererInternals::SsaoStage::~SsaoStage() { cleanUp(); }
