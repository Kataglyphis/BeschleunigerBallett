module;

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "renderer/PathTracingDispatch.hpp"
#include "renderer/pushConstants/PushConstantRayTracing.hpp"

module kataglyphis.vulkan.raytracing_compute;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.shader_helper;

Kataglyphis::VulkanRendererInternals::RaytracingCompute::RaytracingCompute() = default;

void Kataglyphis::VulkanRendererInternals::RaytracingCompute::init(const std::shared_ptr<VulkanDevice> &in_device,
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    device = in_device;
    createPipeline(descriptorSetLayouts);
}

void Kataglyphis::VulkanRendererInternals::RaytracingCompute::shaderHotReload(
  std::span<const vk::DescriptorSetLayout> descriptor_set_layouts)
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    createPipeline(descriptor_set_layouts);
}

void Kataglyphis::VulkanRendererInternals::RaytracingCompute::createPipeline(
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    const std::array<vk::PushConstantRange, 1> push_constants = { vk::PushConstantRange{
      vk::ShaderStageFlagBits::eCompute, 0, sizeof(PushConstantRaytracingBvh) } };
    const ComputePipelineHandles handles = createComputePipeline(device,
      "Resources/ShadersSlang/build/spirv/raytracing/ray_traced_bvh.ray_traced_bvh_main.spv",
      descriptorSetLayouts,
      push_constants);
    pipelineLayout = handles.layout;
    pipeline = handles.pipeline;
}

void Kataglyphis::VulkanRendererInternals::RaytracingCompute::recordCommands(vk::CommandBuffer &commandBuffer,
  VulkanImage &renderImage,
  vk::Extent2D extent,
  std::span<const vk::DescriptorSet> descriptorSets,
  uint32_t raysPerPixel,
  const RayTracedSky &sky)
{
    // eUndefined: the kernel overwrites every pixel, after the last frame's post, bloom and histogram reads of it.
    Kataglyphis::recordImageBarrier(commandBuffer,
      Kataglyphis::buildImageMemoryBarrier(renderImage.getImage(),
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eGeneral,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput | vk::PipelineStageFlagBits2::eFragmentShader
          | vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eNone,
        vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eShaderStorageWrite));

    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, pipelineLayout, 0, descriptorSets, nullptr);

    bool first = true;
    // One sample a pixel of `raysPerPixel` segments, under the path tracer's budget for one dispatch.
    for (const Kataglyphis::PathTracingDispatch &tile :
      Kataglyphis::planPathTracingDispatches(extent.width, extent.height, 1, raysPerPixel, 0)) {
        // The tiles share no pixel, but sync validation tracks a storage image whole.
        if (!first) {
            Kataglyphis::recordMemoryBarrier(commandBuffer,
              vk::PipelineStageFlagBits2::eComputeShader,
              vk::AccessFlagBits2::eShaderStorageWrite,
              vk::PipelineStageFlagBits2::eComputeShader,
              vk::AccessFlagBits2::eShaderStorageWrite);
        }
        first = false;
        const PushConstantRaytracingBvh push{ .width = extent.width,
            .height = extent.height,
            .tile_x = tile.x,
            .tile_y = tile.y,
            .tile_width = tile.width,
            .tile_height = tile.height,
            .sky_mode = sky.mode,
            .skybox_yaw = sky.yaw };
        commandBuffer.pushConstants(
          pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(PushConstantRaytracingBvh), &push);
        commandBuffer.dispatch(
          (tile.width + Kataglyphis::kPathTracingWorkgroupSizeX - 1) / Kataglyphis::kPathTracingWorkgroupSizeX,
          (tile.height + Kataglyphis::kPathTracingWorkgroupSizeY - 1) / Kataglyphis::kPathTracingWorkgroupSizeY,
          1);
    }
}

void Kataglyphis::VulkanRendererInternals::RaytracingCompute::cleanUp()
{
    // Idempotent, and a no-op when init() never ran (the hardware traces, or nothing does).
    if (!device) { return; }
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    device.reset();
}

Kataglyphis::VulkanRendererInternals::RaytracingCompute::~RaytracingCompute() { cleanUp(); }
