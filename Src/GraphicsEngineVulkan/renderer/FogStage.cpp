module;
#include <array>
#include <cstdint>
#include <memory>

#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/PipelineLayoutHelper.hpp"
#include "common/host_device_shared_vars.hpp"

module kataglyphis.vulkan.fog_stage;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.storage_texture;
import kataglyphis.vulkan.texture;

namespace {
// compute/fog_volume_pass.slang's set 1; set 0 is the scene's.
constexpr uint32_t kSlicesBinding = 0;
static_assert(FOG_COLUMNS % FOG_WORKGROUP == 0 && FOG_ROWS % FOG_WORKGROUP == 0,
  "the dispatch must cover the volume, or its last columns keep an old frame's light");
}// namespace

void Kataglyphis::VulkanRendererInternals::FogStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool commandPool,
  vk::DescriptorSetLayout sharedLayout)
{
    device = in_device;
    placeholder = createStorageTexture(device, commandPool, "fog placeholder", { .type = vk::ImageType::e3D });
    descriptors.addBinding(kSlicesBinding, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute);
    if (!descriptors.create(device, "fog volume", 1)) {
        spdlog::error("Failed to create the fog volume's descriptor resources!");
    }
    createPipeline(sharedLayout);
}

void Kataglyphis::VulkanRendererInternals::FogStage::createPipeline(vk::DescriptorSetLayout sharedLayout)
{
    const std::array<vk::DescriptorSetLayout, 2> layouts = { sharedLayout, descriptors.getLayout() };
    const ComputePipelineHandles handles = createComputePipeline(
      device, "Resources/ShadersSlang/build/spirv/compute/fog_volume_pass.fog_volume_main.spv", layouts);
    pipelineLayout = handles.layout;
    pipeline = handles.pipeline;
}

void Kataglyphis::VulkanRendererInternals::FogStage::shaderHotReload(vk::DescriptorSetLayout sharedLayout)
{
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    createPipeline(sharedLayout);
}

void Kataglyphis::VulkanRendererInternals::FogStage::createVolume(vk::CommandPool commandPool)
{
    // Clamped, as the picture's edge must not take the light of the opposite one.
    volume = createStorageTexture(device,
      commandPool,
      "fog volume",
      { .extent = { FOG_COLUMNS, FOG_ROWS, FOG_SLICES },
        .type = vk::ImageType::e3D,
        .addressMode = vk::SamplerAddressMode::eClampToEdge });
    descriptors.writeImage(0, kSlicesBinding, volume->getImageView(), vk::ImageLayout::eGeneral);
}

void Kataglyphis::VulkanRendererInternals::FogStage::recordCommands(vk::CommandBuffer commandBuffer,
  vk::DescriptorSet sharedSet) const
{
    if (volume == nullptr || !pipeline || descriptors.sets().empty()) {
        spdlog::error("FogStage::recordCommands: no volume or no pipeline; the fog's light stays as it was.");
        return;
    }
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    const std::array<vk::DescriptorSet, 2> sets = { sharedSet, descriptors.sets()[0] };
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, pipelineLayout, 0, sets, {});
    // One thread a column, which walks all its slices.
    commandBuffer.dispatch(FOG_COLUMNS / FOG_WORKGROUP, FOG_ROWS / FOG_WORKGROUP, 1);
}

void Kataglyphis::VulkanRendererInternals::FogStage::cleanUp()
{
    // Idempotent: the destructor calls it again as a safety net.
    if (!device) { return; }

    descriptors.cleanUp();
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), pipeline, pipelineLayout);
    for (std::unique_ptr<Texture> *texture : { &volume, &placeholder }) {
        if (*texture) { (*texture)->cleanUp(); }
        texture->reset();
    }

    device.reset();
}
