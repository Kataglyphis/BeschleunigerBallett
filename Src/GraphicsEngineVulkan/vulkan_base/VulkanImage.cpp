module;
#include <memory>

#include <cstdint>
#include <spdlog/spdlog.h>
#include <tuple>
#include <utility>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/ImageLayoutHelper.hpp"
#include "common/Utilities.hpp"

module kataglyphis.vulkan.image;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.command_buffer_manager;

Kataglyphis::VulkanImage::VulkanImage() = default;

Kataglyphis::VulkanImage::VulkanImage(VulkanImage &&other) noexcept
  : device(other.device), image(other.image), allocation(other.allocation), owns_image(other.owns_image),
    image_extent(other.image_extent), image_format(other.image_format), image_samples(other.image_samples)
{
    other.device = nullptr;
    other.image = nullptr;
    other.allocation = VK_NULL_HANDLE;
    other.owns_image = false;
    other.image_extent = vk::Extent2D{};
    other.image_format = vk::Format::eUndefined;
    other.image_samples = vk::SampleCountFlagBits::e1;
}

auto Kataglyphis::VulkanImage::operator=(VulkanImage &&other) noexcept -> VulkanImage &
{
    if (this != &other) {
        cleanUp();

        device = other.device;
        image = other.image;
        allocation = other.allocation;
        owns_image = other.owns_image;
        image_extent = other.image_extent;
        image_format = other.image_format;
        image_samples = other.image_samples;

        other.device = nullptr;
        other.image = nullptr;
        other.allocation = VK_NULL_HANDLE;
        other.owns_image = false;
        other.image_extent = vk::Extent2D{};
        other.image_format = vk::Format::eUndefined;
        other.image_samples = vk::SampleCountFlagBits::e1;
    }

    return *this;
}

void Kataglyphis::VulkanImage::create(const std::shared_ptr<VulkanDevice> &in_device,
  const debug::ObjectName &name,
  uint32_t width,
  uint32_t height,
  uint32_t mip_levels,
  vk::Format format,
  vk::ImageTiling tiling,
  vk::ImageUsageFlags use_flags,
  vk::MemoryPropertyFlags prop_flags,
  uint32_t array_layers,
  vk::ImageCreateFlags create_flags,
  vk::ImageType image_type,
  uint32_t depth,
  vk::SampleCountFlagBits samples)
{
    cleanUp();

    this->device = in_device;
    this->owns_image = true;
    this->image_extent = vk::Extent2D{ width, height };
    this->image_format = format;
    this->image_samples = samples;
    vk::ImageCreateInfo image_create_info{};
    image_create_info.imageType = image_type;// type of image (1D, 2D, 3D)
    image_create_info.extent.width = width;// width if image extent
    image_create_info.extent.height = height;// height if image extent
    image_create_info.extent.depth = depth;// height if image extent
    image_create_info.mipLevels = mip_levels;// number of mipmap levels
    image_create_info.arrayLayers = array_layers;// number of levels in image array
    image_create_info.format = format;// format type of image
    image_create_info.tiling = tiling;// tiling of image ("arranged" for optimal reading)
    image_create_info.initialLayout = vk::ImageLayout::eUndefined;// layout of image data on creation
    image_create_info.usage = use_flags;// bit flags defining what image will be used for
    image_create_info.samples = samples;// number of samples for multisampling
    image_create_info.sharingMode = vk::SharingMode::eExclusive;// whether image can be shared between queues
    image_create_info.flags = create_flags;

    // requiredFlags enforces the requested memory properties exactly.
    VmaAllocationCreateInfo allocation_create_info{};
    allocation_create_info.usage = VMA_MEMORY_USAGE_AUTO;
    allocation_create_info.requiredFlags = static_cast<VkMemoryPropertyFlags>(prop_flags);

    const VkImageCreateInfo &c_image_create_info = static_cast<const VkImageCreateInfo &>(image_create_info);
    VkImage c_image = VK_NULL_HANDLE;
    vkCheck(vmaCreateImage(
              device->getVmaAllocator(), &c_image_create_info, &allocation_create_info, &c_image, &allocation, nullptr),
      "Failed to create image via VMA!");

    image = c_image;
    debug::nameAllocated(device->getLogicalDevice(), device->getVmaAllocator(), allocation, image, name);
}

void Kataglyphis::VulkanImage::transitionImageLayout(vk::Device in_logical_device,
  vk::Queue queue,
  vk::CommandPool command_pool,
  vk::ImageLayout old_layout,
  vk::ImageLayout new_layout,
  vk::ImageAspectFlags aspectMask,
  uint32_t mip_levels,
  uint32_t array_layers)
{
    vk::CommandBuffer command_buffer =
      Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(in_logical_device, command_pool);
    if (!command_buffer) {
        spdlog::error("Skipping image layout transition due to invalid command buffer.");
        return;
    }

    // Through the command-buffer overload, so the barrier logic lives in one place.
    transitionImageLayout(command_buffer, old_layout, new_layout, mip_levels, aspectMask, array_layers);

    // clang-format off: BuildIntegrity reads a submit's result off the call's own line.
    bool const transition_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(
      in_logical_device, command_pool, queue, command_buffer);
    // clang-format on
    if (!transition_submitted) { spdlog::error("Failed to submit image layout transition commands."); }
}

void Kataglyphis::VulkanImage::transitionImageLayout(vk::CommandBuffer command_buffer,
  vk::ImageLayout old_layout,
  vk::ImageLayout new_layout,
  uint32_t mip_levels,
  vk::ImageAspectFlags aspectMask,
  uint32_t array_layers)
{
    // Stages and access derive from the layouts; eAllCommands for shader-read layouts lets any later reader wait.
    Kataglyphis::recordImageBarrier(command_buffer,
      Kataglyphis::buildImageMemoryBarrier(image,
        old_layout,
        new_layout,
        Kataglyphis::pipelineStageForLayout(old_layout),
        Kataglyphis::accessFlagsForImageLayout(old_layout),
        Kataglyphis::pipelineStageForLayout(new_layout),
        Kataglyphis::accessFlagsForImageLayout(new_layout),
        aspectMask,
        0,
        mip_levels,
        0,
        array_layers));
}

void Kataglyphis::VulkanImage::setImage(vk::Image in_image)
{
    this->image = in_image;
    // Wrapped images (swapchain images, say) belong to their creator; destroying them here would double free.
    this->owns_image = false;
    this->image_extent = vk::Extent2D{};
    this->image_format = vk::Format::eUndefined;
    this->image_samples = vk::SampleCountFlagBits::e1;
}

void Kataglyphis::VulkanImage::cleanUp()
{
    if (owns_image && device != nullptr && image) {
        vmaDestroyImage(device->getVmaAllocator(), static_cast<VkImage>(image), allocation);
    }

    image = nullptr;
    allocation = VK_NULL_HANDLE;
    owns_image = false;
    image_extent = vk::Extent2D{};
    image_format = vk::Format::eUndefined;
    image_samples = vk::SampleCountFlagBits::e1;
}

Kataglyphis::VulkanImage::~VulkanImage() { cleanUp(); }
