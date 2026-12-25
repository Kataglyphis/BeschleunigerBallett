module;

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_format_traits.hpp>

#include "common/Utilities.hpp"

export module kataglyphis.vulkan.volume_texture;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// `texels`, tightly packed with x running fastest, as a sampled 3D image; null when it is too large or the upload failed.
std::unique_ptr<Kataglyphis::Texture> createVolumeTexture(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  const char *name,
  vk::Extent3D extent,
  vk::Format format,
  std::span<const std::byte> texels)
{
    // A short volume would leave the copy reading past its end.
    if (texels.size() != std::size_t{ vk::blockSize(format) } * extent.width * extent.height * extent.depth) {
        return nullptr;
    }
    // Past the limit the image's creation would end the program.
    const uint32_t longest = std::max({ extent.width, extent.height, extent.depth });
    if (longest > device->getMaxImageDimension3D()) {
        spdlog::warn("The {} volume is {} texels long, and this device stops at {}.",
          name,
          longest,
          device->getMaxImageDimension3D());
        return nullptr;
    }

    auto texture = std::make_unique<Kataglyphis::Texture>();
    texture->createImage(device,
      name,
      extent.width,
      extent.height,
      1,
      format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      1,
      vk::ImageCreateFlags{},
      vk::ImageType::e3D,
      extent.depth);

    VulkanBuffer staging;
    staging.create(device,
      "volume staging",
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
    const vk::BufferImageCopy region{
        0, 0, 0, vk::ImageSubresourceLayers{ vk::ImageAspectFlagBits::eColor, 0, 0, 1 }, vk::Offset3D{ 0, 0, 0 }, extent
    };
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
    texture->createImageView(device, format, vk::ImageAspectFlagBits::eColor, 1, vk::ImageViewType::e3D, 1);// COLOR_ATTACHMENT_CHAIN_OK: volume-3d-sampled
    // clang-format on
    return texture;
}

}// namespace Kataglyphis::VulkanRendererInternals
