module;
#include "common/FormatHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/Utilities.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "scene/atmospheric_effects/clouds/CloudDispatch.hpp"
#include "scene/atmospheric_effects/clouds/CloudShadowKey.hpp"
#include <array>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.clouds;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.storage_texture;
import kataglyphis.vulkan.command_buffer_manager;

namespace Kataglyphis {

using VulkanRendererInternals::createStorageTexture;

void Clouds::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool commandPool,
  vk::DescriptorSetLayout sharedLayout,
  vk::Extent2D sceneExtent,
  uint32_t in_imageCount)
{
    device = in_device;
    extent = sceneExtent;
    imageCount = in_imageCount;
    createTextures(commandPool);
    createDescriptorSets();
    createComputePipelines(sharedLayout);
    dispatchNoiseGeneration(commandPool);
}

void Clouds::createTextures(vk::CommandPool commandPool)
{
    // 3D Texture for Noise
    cloudNoiseTexture = createStorageTexture(device,
      commandPool,
      "cloud noise",
      { .extent = { kNoiseVolumeExtent, kNoiseVolumeExtent, kNoiseVolumeExtent }, .type = vk::ImageType::e3D });
    // One float a texel, the optical depth, as OxidANT's bake writes it: R32 is a storage format every device has.
    cloudShadowTexture = createStorageTexture(device,
      commandPool,
      "cloud shadow",
      { .extent = { kCloudShadowExtent, kCloudShadowExtent, 1 }, .format = vk::Format::eR32Sfloat });
    shadowBakes.forget();
}

void Clouds::createOutput(vk::CommandBuffer commandBuffer)
{
    // Full resolution: one cloud texel per scene pixel, matching the scene depth it reads.
    cloudOutputTexture =
      createStorageTexture(device, commandBuffer, "clouds", { .extent = { extent.width, extent.height, 1 } });
}

void Clouds::createHalfTarget(vk::CommandBuffer commandBuffer)
{
    cloudHalfTexture = createStorageTexture(device,
      commandBuffer,
      "clouds half",
      { .extent = { cloudHalfExtent(extent.width), cloudHalfExtent(extent.height), 1 } });
}

vk::DescriptorSet
  Clouds::writeFrameSet(uint32_t imageIndex, uint32_t stage, const SceneDepth &depth, vk::ImageView target)
{
    const uint32_t set = imageIndex * kCloudSetsPerImage + stage;
    if (set >= cloudDescriptors.sets().size() || !depth.view || !target) {
        spdlog::error("Clouds: no set, scene depth or target for image {}; drawing no clouds.", imageIndex);
        return {};
    }
    cloudDescriptors.writeImage(set, 0, target, vk::ImageLayout::eGeneral);
    cloudDescriptors.writeImage(set, 2, depth.view, depth.layout);
    // The depth as its own spread says no sample lies farther, so the march stays single.
    cloudDescriptors.writeImage(set, 4, depth.spread ? depth.spread : depth.view, depth.layout);
    // Only the upsample reads the half-resolution march; without one the target fills the binding nothing reads.
    const vk::ImageView march = cloudHalfTexture ? cloudHalfTexture->getImageView() : target;
    cloudDescriptors.writeImage(set, 3, march, vk::ImageLayout::eGeneral);
    return cloudDescriptors.sets()[set];
}

void Clouds::createFrameSets()
{
    cloudDescriptors.cleanUp();
    cloudDescriptors.addBinding(0, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(2, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(3, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(4, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute);
    if (!cloudDescriptors.create(device, "clouds", imageCount * kCloudSetsPerImage)) {
        spdlog::error("Failed to create cloud descriptor resources!");
        return;
    }
    for (uint32_t set = 0; set < cloudDescriptors.sets().size(); ++set) {
        cloudDescriptors.writeImage(
          set, 1, cloudNoiseTexture->getImageView(), vk::ImageLayout::eGeneral, cloudNoiseTexture->getSampler());
    }
}

void Clouds::createDescriptorSets()
{
    createFrameSets();

    noiseDescriptors.addBinding(0, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute);
    if (!noiseDescriptors.create(device, "cloud noise", 1)) {
        spdlog::error("Failed to create noise descriptor resources!");
    }

    noiseDescriptors.writeImage(0, 0, cloudNoiseTexture->getImageView(), vk::ImageLayout::eGeneral);

    shadowDescriptors.addBinding(0, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eCompute);
    if (!shadowDescriptors.create(device, "cloud shadow", 1)) {
        spdlog::error("Failed to create cloud shadow descriptor resources!");
    }
    shadowDescriptors.writeImage(0, 0, cloudShadowTexture->getImageView(), vk::ImageLayout::eGeneral);
    shadowDescriptors.writeImage(
      0, 1, cloudNoiseTexture->getImageView(), vk::ImageLayout::eGeneral, cloudNoiseTexture->getSampler());
}

void Clouds::createComputePipelines(vk::DescriptorSetLayout sharedLayout)
{
    // Build-SlangShaders.ps1 emits this SPIR-V; the paths resolve from the repo root.

    // cloud specific set AND sharedRenderDescriptorSet
    std::array<vk::DescriptorSetLayout, 2> cloudLayouts = { cloudDescriptors.getLayout(), sharedLayout };
    ComputePipelineHandles cloudHandles =
      createComputePipeline(device, "Resources/ShadersSlang/build/spirv/compute/clouds.clouds_main.spv", cloudLayouts);
    cloudPipelineLayout = cloudHandles.layout;
    cloudComputePipeline = cloudHandles.pipeline;

    ComputePipelineHandles upsampleHandles = createComputePipeline(
      device, "Resources/ShadersSlang/build/spirv/compute/clouds.cloud_upsample_main.spv", cloudLayouts);
    upsamplePipelineLayout = upsampleHandles.layout;
    upsampleComputePipeline = upsampleHandles.pipeline;

    // The bake reads the scene UBO's clouds and sun from the shared set, as the march does.
    std::array<vk::DescriptorSetLayout, 2> shadowLayouts = { shadowDescriptors.getLayout(), sharedLayout };
    ComputePipelineHandles shadowHandles = createComputePipeline(
      device, "Resources/ShadersSlang/build/spirv/compute/cloud_shadow_pass.cloud_shadow_main.spv", shadowLayouts);
    shadowPipelineLayout = shadowHandles.layout;
    shadowComputePipeline = shadowHandles.pipeline;

    // Noise pipeline (Slang-emitted SPIR-V)
    std::array<vk::DescriptorSetLayout, 1> noiseLayouts = { noiseDescriptors.getLayout() };
    ComputePipelineHandles noiseHandles = createComputePipeline(
      device, "Resources/ShadersSlang/build/spirv/compute/noise_volume.noise_main.spv", noiseLayouts);
    noisePipelineLayout = noiseHandles.layout;
    noiseComputePipeline = noiseHandles.pipeline;
}

void Clouds::dispatchNoiseGeneration(vk::CommandPool commandPool)
{
    // Graphics family only, so the eExclusive noise volume never needs a queue-family ownership transfer.
    if (!device->graphicsFamilySupportsCompute()) {
        spdlog::warn(
          "Graphics queue family does not support compute; skipping noise generation dispatch "
          "(cloud noise volume will render as uniform haze).");
        return;
    }

    vk::CommandBuffer commandBuffer = Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(
      device->getLogicalDevice(), commandPool);
    if (!commandBuffer) {
        spdlog::error("Clouds::dispatchNoiseGeneration: failed to begin command buffer, skipping noise generation.");
        return;
    }

    const vk::DescriptorSet noiseDescriptorSet = noiseDescriptors.sets()[0];
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, noiseComputePipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, noisePipelineLayout, 0, 1, &noiseDescriptorSet, 0, nullptr);

    // noise texture is kNoiseVolumeExtent^3, workgroup size is kNoiseWorkgroupSize^3
    commandBuffer.dispatch(kNoiseVolumeExtent / kNoiseWorkgroupSize,
      kNoiseVolumeExtent / kNoiseWorkgroupSize,
      kNoiseVolumeExtent / kNoiseWorkgroupSize);

    // clang-format off: BuildIntegrity reads a submit's result off the call's own line.
    bool const dispatch_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), commandBuffer);
    // clang-format on
    if (!dispatch_submitted) {
        spdlog::error(
          "Clouds::dispatchNoiseGeneration: failed to submit noise dispatch commands (cloud noise "
          "volume will render as uniform haze).");
    }
}

void Clouds::shaderHotReload(vk::DescriptorSetLayout sharedLayout)
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), cloudComputePipeline, cloudPipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), upsampleComputePipeline, upsamplePipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), noiseComputePipeline, noisePipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), shadowComputePipeline, shadowPipelineLayout);
    // The noise volume is content, not pipeline state, so it is not regenerated.
    createComputePipelines(sharedLayout);
    // A reloaded bake may write another map, so the next frame bakes again.
    shadowBakes.forget();
}

void Clouds::recordComputeCommands(vk::CommandBuffer &commandBuffer,
  std::span<const vk::DescriptorSet> descriptorSets,
  uint32_t imageIndex,
  const SceneDepth &depth)
{
    if (descriptorSets.empty()) {
        spdlog::error("Clouds::recordComputeCommands called with an empty shared descriptor set span");
        return;
    }

    Kataglyphis::Texture *const target = cloudHalfTexture ? cloudHalfTexture.get() : cloudOutputTexture.get();
    const vk::DescriptorSet cloudDescriptorSet =
      writeFrameSet(imageIndex, kCloudMarchSet, depth, target != nullptr ? target->getImageView() : vk::ImageView{});
    if (!cloudDescriptorSet) { return; }
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, cloudComputePipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, cloudPipelineLayout, 0, 1, &cloudDescriptorSet, 0, nullptr);

    // Also bind the shared rendering descriptor set (which was passed to us as layout 1)
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, cloudPipelineLayout, 1, 1, &descriptorSets[0], 0, nullptr);

    const uint32_t march_width = cloudHalfTexture ? cloudHalfExtent(extent.width) : extent.width;
    const uint32_t march_height = cloudHalfTexture ? cloudHalfExtent(extent.height) : extent.height;
    commandBuffer.dispatch((march_width + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      (march_height + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      1);
}

void Clouds::recordUpsampleCommands(vk::CommandBuffer &commandBuffer,
  std::span<const vk::DescriptorSet> descriptorSets,
  uint32_t imageIndex,
  const SceneDepth &depth)
{
    if (descriptorSets.empty()) {
        spdlog::error("Clouds::recordUpsampleCommands called with an empty shared descriptor set span");
        return;
    }

    if (!cloudHalfTexture || !cloudOutputTexture) {
        spdlog::error("Clouds::recordUpsampleCommands: no half-resolution march to fill the output from");
        return;
    }

    const vk::DescriptorSet upsampleDescriptorSet =
      writeFrameSet(imageIndex, kCloudUpsampleSet, depth, cloudOutputTexture->getImageView());
    if (!upsampleDescriptorSet) { return; }
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, upsampleComputePipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, upsamplePipelineLayout, 0, 1, &upsampleDescriptorSet, 0, nullptr);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, upsamplePipelineLayout, 1, 1, &descriptorSets[0], 0, nullptr);

    commandBuffer.dispatch((extent.width + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      (extent.height + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      1);
}

void Clouds::recordShadowBakeCommands(vk::CommandBuffer &commandBuffer,
  std::span<const vk::DescriptorSet> descriptorSets,
  const CloudShadowKey &key)
{
    if (descriptorSets.empty()) {
        spdlog::error("Clouds::recordShadowBakeCommands called with an empty shared descriptor set span");
        return;
    }

    const vk::DescriptorSet shadowDescriptorSet = shadowDescriptors.sets()[0];
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, shadowComputePipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, shadowPipelineLayout, 0, 1, &shadowDescriptorSet, 0, nullptr);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, shadowPipelineLayout, 1, 1, &descriptorSets[0], 0, nullptr);
    commandBuffer.dispatch(
      kCloudShadowExtent / kCloudShadowWorkgroupSize, kCloudShadowExtent / kCloudShadowWorkgroupSize, 1);
    shadowBakes.record(key);
}

void Clouds::recreateFrameResources(const RetireSink &retire,
  vk::CommandBuffer commandBuffer,
  vk::Extent2D sceneExtent,
  uint32_t new_imageCount)
{
    extent = sceneExtent;
    if (std::exchange(imageCount, new_imageCount) != new_imageCount) { createFrameSets(); }
    if (cloudOutputTexture) {
        retireInto(retire, takeOutput());
        createOutput(commandBuffer);
    }
    if (cloudHalfTexture) {
        retireInto(retire, takeHalfTarget());
        createHalfTarget(commandBuffer);
    }
}

void Clouds::cleanUp()
{
    // Idempotent: the destructor calls it again as a safety net.
    if (!device) { return; }

    cloudDescriptors.cleanUp();
    noiseDescriptors.cleanUp();
    shadowDescriptors.cleanUp();
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), shadowComputePipeline, shadowPipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), noiseComputePipeline, noisePipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), cloudComputePipeline, cloudPipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), upsampleComputePipeline, upsamplePipelineLayout);
    if (cloudNoiseTexture) { cloudNoiseTexture->cleanUp(); }
    cloudNoiseTexture.reset();
    if (cloudOutputTexture) { cloudOutputTexture->cleanUp(); }
    cloudOutputTexture.reset();
    if (cloudHalfTexture) { cloudHalfTexture->cleanUp(); }
    cloudHalfTexture.reset();
    if (cloudShadowTexture) { cloudShadowTexture->cleanUp(); }
    cloudShadowTexture.reset();
    shadowBakes.forget();

    device.reset();
}

}// namespace Kataglyphis
