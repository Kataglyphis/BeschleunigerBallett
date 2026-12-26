module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"

module kataglyphis.vulkan.uploaded_table;

import kataglyphis.vulkan.bloom_stage;

namespace Kataglyphis {

namespace {
    // Every device samples it, none has to filter it: a shader that blends texels does so itself.
    constexpr vk::Format kTableFormat = vk::Format::eR32G32B32A32Sfloat;

    std::size_t tableBytes(vk::Extent2D size) { return sizeof(float) * 4 * size.width * size.height; }
}// namespace

UploadedTable::UploadedTable() = default;

UploadedTable::~UploadedTable() { cleanUp(); }

void UploadedTable::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool commandPool,
  const char *in_name,
  vk::Extent2D in_size,
  uint32_t imageCount)
{
    device = in_device;
    name = in_name;
    size = in_size;
    table.createImage(device,
      name,
      size.width,
      size.height,
      1,
      kTableFormat,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    // clang-format off: BuildIntegrity wants the call, its eColor aspect and the marker on one line.
    table.createImageView(device, kTableFormat, vk::ImageAspectFlagBits::eColor, 1);// COLOR_ATTACHMENT_CHAIN_OK: uploaded-table-one-layer-sampled
    // clang-format on
    view = table.getImageView();

    // Black until the first upload: a descriptor may name the table before any frame has read it.
    const std::array<vk::Image, 1> images = { table.getImage() };
    VulkanRendererInternals::clearToShaderRead(
      device, commandPool, images, vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } });
    createFrameResources(imageCount);
}

void UploadedTable::createFrameResources(uint32_t imageCount)
{
    for (VulkanBuffer &buffer : staging) { buffer.cleanUp(); }
    staging.clear();
    staging.resize(imageCount);
    for (uint32_t i = 0; i < imageCount; ++i) {
        staging[i].create(device,
          debug::ObjectName("uploaded table staging", i),
          tableBytes(size),
          vk::BufferUsageFlagBits::eTransferSrc,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
}

void UploadedTable::recordUpload(vk::CommandBuffer commandBuffer, uint32_t imageIndex, std::span<const float> texels)
{
    if (imageIndex >= staging.size() || texels.size_bytes() != tableBytes(size)) {
        spdlog::error(
          "UploadedTable: no staging buffer for image {} or {} floats for the {}x{} texels; it stays as it was.",
          imageIndex,
          texels.size(),
          size.width,
          size.height);
        return;
    }
    // This image's last frame has finished, so nothing reads its staging buffer.
    std::memcpy(staging[imageIndex].getMappedData(), texels.data(), texels.size_bytes());

    const auto barrier = [&](vk::ImageLayout from,
                           vk::ImageLayout to,
                           vk::PipelineStageFlags2 srcStage,
                           vk::AccessFlags2 srcAccess,
                           vk::PipelineStageFlags2 dstStage,
                           vk::AccessFlags2 dstAccess) {
        recordImageBarrier(
          commandBuffer, buildImageMemoryBarrier(table.getImage(), from, to, srcStage, srcAccess, dstStage, dstAccess));
    };
    // Frames in flight still read the old table: the copy waits for them, then overwrites every texel.
    barrier(vk::ImageLayout::eUndefined,
      vk::ImageLayout::eTransferDstOptimal,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eNone,
      vk::PipelineStageFlagBits2::eCopy,
      vk::AccessFlagBits2::eTransferWrite);
    const vk::BufferImageCopy region{ 0,
        0,
        0,
        vk::ImageSubresourceLayers{ vk::ImageAspectFlagBits::eColor, 0, 0, 1 },
        vk::Offset3D{ 0, 0, 0 },
        vk::Extent3D{ size.width, size.height, 1 } };
    commandBuffer.copyBufferToImage(
      staging[imageIndex].getBuffer(), table.getImage(), vk::ImageLayout::eTransferDstOptimal, region);
    barrier(vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eCopy,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eShaderSampledRead);
}

void UploadedTable::cleanUp()
{
    // Idempotent: the destructor calls it again as a safety net.
    if (!device) { return; }
    for (VulkanBuffer &buffer : staging) { buffer.cleanUp(); }
    staging.clear();
    table.cleanUp();
    view = nullptr;
    device.reset();
}

}// namespace Kataglyphis
