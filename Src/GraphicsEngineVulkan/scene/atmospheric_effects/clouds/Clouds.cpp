module;
#include "common/FormatHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/Utilities.hpp"
#include "scene/atmospheric_effects/clouds/CloudDispatch.hpp"
#include "scene/atmospheric_effects/clouds/CloudShadowKey.hpp"
#include <array>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.clouds;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.command_buffer_manager;

namespace Kataglyphis {

namespace {
    // The set of `stage` that reads `variant`: the variants' sets follow one another, kCloudStageCount apart.
    uint32_t cloudSet(uint32_t stage, Clouds::DepthVariant variant)
    { return static_cast<uint32_t>(variant) * kCloudStageCount + stage; }
}// namespace

void Clouds::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool commandPool,
  vk::DescriptorSetLayout sharedLayout,
  uint32_t in_width,
  uint32_t in_height)
{
    device = in_device;
    width = in_width;
    height = in_height;
    createTextures(commandPool);
    createDescriptorSets();
    createComputePipelines(sharedLayout);
    dispatchNoiseGeneration(commandPool);
}

std::unique_ptr<Kataglyphis::Texture> Clouds::createStorageTexture(vk::CommandPool commandPool,
  const char *name,
  uint32_t w,
  uint32_t h,
  uint32_t depth,
  vk::ImageType type,
  vk::ImageViewType viewType,
  vk::Format format)
{
    auto texture = std::make_unique<Texture>();
    texture->createImage(device,
      name,
      w,
      h,
      1,
      format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      1,
      vk::ImageCreateFlags{},
      type,
      depth);
    // clang-format off: BuildIntegrity wants the call, its eColor aspect and the marker on one line.
    texture->createImageView(device, format, vk::ImageAspectFlagBits::eColor, 1, viewType, 1);// COLOR_ATTACHMENT_CHAIN_OK: storage-texture-3d-or-array-view-type
    // clang-format on
    texture->createTextureSampler(device);

    vk::CommandBuffer commandBuffer = Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(
      device->getLogicalDevice(), commandPool);
    if (!commandBuffer) {
        // Fatal rather than a null texture: the post pipeline's binding 1 is not optional.
        vkFail("Clouds: failed to begin a command buffer for a storage texture!");
    }
    texture->getVulkanImage().transitionImageLayout(
      commandBuffer, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, 1, vk::ImageAspectFlagBits::eColor);
    // clang-format off: BuildIntegrity reads a submit's result off the call's own line.
    bool const transition_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), commandBuffer);
    // clang-format on
    if (!transition_submitted) {
        // Fatal too: the descriptor written later declares eGeneral for an image still in eUndefined.
        vkFail("Clouds: failed to submit the layout transition for a storage texture!");
    }

    return texture;
}

void Clouds::createTextures(vk::CommandPool commandPool)
{
    // 3D Texture for Noise
    cloudNoiseTexture = createStorageTexture(commandPool,
      "cloud noise",
      kNoiseVolumeExtent,
      kNoiseVolumeExtent,
      kNoiseVolumeExtent,
      vk::ImageType::e3D,
      vk::ImageViewType::e3D);
    // One float a texel, the optical depth, as OxidANT's bake writes it: R32 is a storage format every device has.
    cloudShadowTexture = createStorageTexture(commandPool,
      "cloud shadow",
      kCloudShadowExtent,
      kCloudShadowExtent,
      1,
      vk::ImageType::e2D,
      vk::ImageViewType::e2D,
      vk::Format::eR32Sfloat);
    shadowBakes.forget();
}

void Clouds::createFrameTargets(vk::CommandPool commandPool)
{
    createFrameTextures(commandPool);
    writeFrameTextureDescriptors();
}

void Clouds::createFrameTextures(vk::CommandPool commandPool)
{
    // Full resolution: one cloud texel per scene pixel, matching the scene depth it reads.
    cloudOutputTexture =
      createStorageTexture(commandPool, "clouds", width, height, 1, vk::ImageType::e2D, vk::ImageViewType::e2D);
    // Both exist while the clouds draw, so switching half resolution rewrites no descriptor.
    cloudHalfTexture = createStorageTexture(commandPool,
      "clouds half",
      cloudHalfExtent(width),
      cloudHalfExtent(height),
      1,
      vk::ImageType::e2D,
      vk::ImageViewType::e2D);
}

void Clouds::writeFrameTextureDescriptors()
{
    const vk::ImageView output_view = cloudOutputTexture->getImageView();
    const vk::ImageView half_view = cloudHalfTexture->getImageView();
    for (const DepthVariant variant : { DepthVariant::DrawnPath, DepthVariant::ForwardPrepass }) {
        cloudDescriptors.writeImage(cloudSet(kCloudFullMarchSet, variant), 0, output_view, vk::ImageLayout::eGeneral);
        cloudDescriptors.writeImage(cloudSet(kCloudHalfMarchSet, variant), 0, half_view, vk::ImageLayout::eGeneral);
        cloudDescriptors.writeImage(cloudSet(kCloudUpsampleSet, variant), 0, output_view, vk::ImageLayout::eGeneral);
    }
    for (uint32_t set = 0; set < kCloudDescriptorSetCount; ++set) {
        cloudDescriptors.writeImage(set, 3, half_view, vk::ImageLayout::eGeneral);
    }
}

void Clouds::createDescriptorSets()
{
    cloudDescriptors.addBinding(0, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(2, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(3, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute);
    if (!cloudDescriptors.create(device, "clouds", kCloudDescriptorSetCount)) {
        spdlog::error("Failed to create cloud descriptor resources!");
    }

    noiseDescriptors.addBinding(0, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute);
    if (!noiseDescriptors.create(device, "cloud noise", 1)) {
        spdlog::error("Failed to create noise descriptor resources!");
    }

    for (uint32_t set = 0; set < kCloudDescriptorSetCount; ++set) {
        cloudDescriptors.writeImage(
          set, 1, cloudNoiseTexture->getImageView(), vk::ImageLayout::eGeneral, cloudNoiseTexture->getSampler());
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
  bool halfResolution,
  DepthVariant variant)
{
    if (descriptorSets.empty()) {
        spdlog::error("Clouds::recordComputeCommands called with an empty shared descriptor set span");
        return;
    }

    const vk::DescriptorSet cloudDescriptorSet =
      cloudDescriptors.sets()[cloudSet(halfResolution ? kCloudHalfMarchSet : kCloudFullMarchSet, variant)];
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, cloudComputePipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, cloudPipelineLayout, 0, 1, &cloudDescriptorSet, 0, nullptr);

    // Also bind the shared rendering descriptor set (which was passed to us as layout 1)
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, cloudPipelineLayout, 1, 1, &descriptorSets[0], 0, nullptr);

    const uint32_t march_width = halfResolution ? cloudHalfExtent(width) : width;
    const uint32_t march_height = halfResolution ? cloudHalfExtent(height) : height;
    commandBuffer.dispatch((march_width + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      (march_height + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      1);
}

void Clouds::recordUpsampleCommands(vk::CommandBuffer &commandBuffer,
  std::span<const vk::DescriptorSet> descriptorSets,
  DepthVariant variant)
{
    if (descriptorSets.empty()) {
        spdlog::error("Clouds::recordUpsampleCommands called with an empty shared descriptor set span");
        return;
    }

    const vk::DescriptorSet upsampleDescriptorSet = cloudDescriptors.sets()[cloudSet(kCloudUpsampleSet, variant)];
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, upsampleComputePipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, upsamplePipelineLayout, 0, 1, &upsampleDescriptorSet, 0, nullptr);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, upsamplePipelineLayout, 1, 1, &descriptorSets[0], 0, nullptr);

    commandBuffer.dispatch((width + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
      (height + kCloudWorkgroupSize - 1) / kCloudWorkgroupSize,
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

void Clouds::setSceneDepth(vk::ImageView sceneDepthView, vk::ImageLayout layout, DepthVariant variant)
{
    for (uint32_t stage = 0; stage < kCloudStageCount; ++stage) {
        cloudDescriptors.writeImage(cloudSet(stage, variant), 2, sceneDepthView, layout);
    }
}

void Clouds::recreateFrameResources(vk::CommandPool commandPool, uint32_t new_width, uint32_t new_height)
{
    width = new_width;
    height = new_height;
    if (!hasFrameTargets()) { return; }

    cloudOutputTexture->cleanUp();
    if (cloudHalfTexture) { cloudHalfTexture->cleanUp(); }

    createFrameTargets(commandPool);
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
