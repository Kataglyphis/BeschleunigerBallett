module;

#include <cstdint>
#include <memory>
#include <vulkan/vulkan.hpp>

#include "common/Utilities.hpp"

export module kataglyphis.vulkan.storage_texture;

import kataglyphis.vulkan.command_buffer_manager;
// Re-exported: createStorageTexture takes a debug::ObjectName.
export import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

struct StorageTextureShape
{
    vk::Extent3D extent{ 1, 1, 1 };
    // e2D or e3D; the view takes the same.
    vk::ImageType type = vk::ImageType::e2D;
    vk::Format format = vk::Format::eR16G16B16A16Sfloat;
    vk::SamplerAddressMode addressMode = vk::SamplerAddressMode::eRepeat;
};

// A texture that compute writes and other passes sample, both in eGeneral, where `commandBuffer` brings it.
std::unique_ptr<Kataglyphis::Texture> createStorageTexture(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandBuffer commandBuffer,
  const debug::ObjectName &name,
  const StorageTextureShape &shape)
{
    auto texture = std::make_unique<Kataglyphis::Texture>();
    texture->createImage(device,
      name,
      shape.extent.width,
      shape.extent.height,
      1,
      shape.format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      1,
      vk::ImageCreateFlags{},
      shape.type,
      shape.extent.depth);
    const vk::ImageViewType view = shape.type == vk::ImageType::e3D ? vk::ImageViewType::e3D : vk::ImageViewType::e2D;
    // clang-format off: BuildIntegrity wants the call, its eColor aspect and the marker on one line.
    texture->createImageView(device, shape.format, vk::ImageAspectFlagBits::eColor, 1, view, 1);// COLOR_ATTACHMENT_CHAIN_OK: storage-texture-2d-or-3d-in-general
    // clang-format on
    texture->createTextureSampler(device, vk::Filter::eLinear, shape.addressMode);
    texture->getVulkanImage().transitionImageLayout(
      commandBuffer, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, 1, vk::ImageAspectFlagBits::eColor);
    return texture;
}

// The same through a submit of its own, which it waits for.
std::unique_ptr<Kataglyphis::Texture> createStorageTexture(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  const debug::ObjectName &name,
  const StorageTextureShape &shape)
{
    vk::CommandBuffer commandBuffer = CommandBufferManager::beginCommandBuffer(device->getLogicalDevice(), commandPool);
    // Fatal rather than a null texture: the sets that bind it have no other image to hold.
    if (!commandBuffer) { vkFail("Failed to begin a command buffer for a storage texture!"); }
    std::unique_ptr<Kataglyphis::Texture> texture = createStorageTexture(device, commandBuffer, name, shape);
    // clang-format off: BuildIntegrity reads a submit's result off the call's own line.
    bool const transition_submitted = CommandBufferManager::endAndSubmitCommandBuffer(device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), commandBuffer);
    // clang-format on
    // Fatal too: the descriptor written later declares eGeneral for an image still in eUndefined.
    if (!transition_submitted) { vkFail("Failed to submit the layout transition for a storage texture!"); }
    return texture;
}

}// namespace Kataglyphis::VulkanRendererInternals
