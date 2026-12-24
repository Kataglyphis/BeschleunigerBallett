module;

#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vulkan/vulkan.hpp>

#include "common/Utilities.hpp"

export module kataglyphis.vulkan.color_table_texture;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// `size` colours a side as a 3D image that post fetches unfiltered; null when the upload failed.
std::unique_ptr<Kataglyphis::Texture> createColorTableTexture(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  uint32_t size,
  std::span<const float> texels)
{
    constexpr vk::Format format = vk::Format::eR32G32B32A32Sfloat;
    // A short table would leave the copy reading past its end.
    if (texels.size() != std::size_t{ 4 } * size * size * size) { return nullptr; }

    auto texture = std::make_unique<Kataglyphis::Texture>();
    texture->createImage(device,
      "color table",
      size,
      size,
      1,
      format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      1,
      vk::ImageCreateFlags{},
      vk::ImageType::e3D,
      size);

    VulkanBuffer staging;
    staging.create(device,
      "color table staging",
      texels.size_bytes(),
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    std::memcpy(staging.getMappedData(), texels.data(), texels.size_bytes());

    vk::CommandBuffer commandBuffer = CommandBufferManager::beginCommandBuffer(device->getLogicalDevice(), commandPool);
    if (!commandBuffer) {
        staging.cleanUp();
        texture->cleanUp();
        return nullptr;
    }
    texture->getVulkanImage().transitionImageLayout(commandBuffer,
      vk::ImageLayout::eUndefined,
      vk::ImageLayout::eTransferDstOptimal,
      1,
      vk::ImageAspectFlagBits::eColor);
    const vk::BufferImageCopy region{ 0,
        0,
        0,
        vk::ImageSubresourceLayers{ vk::ImageAspectFlagBits::eColor, 0, 0, 1 },
        vk::Offset3D{ 0, 0, 0 },
        vk::Extent3D{ size, size, size } };
    commandBuffer.copyBufferToImage(
      staging.getBuffer(), texture->getImage(), vk::ImageLayout::eTransferDstOptimal, region);
    texture->getVulkanImage().transitionImageLayout(commandBuffer,
      vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      1,
      vk::ImageAspectFlagBits::eColor);
    // clang-format off: BuildIntegrity reads a submit's result off the call's own line.
    const bool submitted = CommandBufferManager::endAndSubmitCommandBuffer(device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), commandBuffer);
    // clang-format on
    staging.cleanUp();
    if (!submitted) {
        texture->cleanUp();
        return nullptr;
    }

    // clang-format off: BuildIntegrity wants the call, its eColor aspect and the marker on one line.
    texture->createImageView(device, format, vk::ImageAspectFlagBits::eColor, 1, vk::ImageViewType::e3D, 1);// COLOR_ATTACHMENT_CHAIN_OK: color-table-3d-sampled
    // clang-format on
    return texture;
}

}// namespace Kataglyphis::VulkanRendererInternals
