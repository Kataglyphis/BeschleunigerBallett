module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

#include <glm/glm.hpp>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "scene/sky_box/SkyBaker.hpp"
#include "scene/sky_box/SkyboxFaces.hpp"

module kataglyphis.vulkan.computed_sky;

import kataglyphis.vulkan.bloom_stage;

namespace Kataglyphis {

namespace {
    // Every device samples it, none has to filter it: sky_view.slang blends its four texels itself.
    constexpr vk::Format kTableFormat = vk::Format::eR32G32B32A32Sfloat;
    constexpr vk::DeviceSize kTableBytes = kSkyTableFloats * sizeof(float);
}// namespace

ComputedSky::ComputedSky() = default;

ComputedSky::~ComputedSky() { cleanUp(); }

void ComputedSky::init(const std::shared_ptr<VulkanDevice> &in_device, vk::CommandPool commandPool, uint32_t imageCount)
{
    device = in_device;
    table.createImage(device,
      "computed sky table",
      kSkyTableWidth,
      kSkyTableHeight,
      1,
      kTableFormat,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    // clang-format off: BuildIntegrity wants the call, its eColor aspect and the marker on one line.
    table.createImageView(device, kTableFormat, vk::ImageAspectFlagBits::eColor, 1);// COLOR_ATTACHMENT_CHAIN_OK: computed-sky-table-one-layer-sampled
    // clang-format on
    tableView = table.getImageView();

    // Black until the first upload: a descriptor may name the table before any frame has drawn the sky.
    const std::array<vk::Image, 1> images = { table.getImage() };
    VulkanRendererInternals::clearToShaderRead(
      device, commandPool, images, vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } });
    createFrameResources(imageCount);
}

void ComputedSky::createFrameResources(uint32_t imageCount)
{
    for (VulkanBuffer &buffer : staging) { buffer.cleanUp(); }
    staging.clear();
    staging.resize(imageCount);
    for (uint32_t i = 0; i < imageCount; ++i) {
        staging[i].create(device,
          debug::ObjectName("computed sky staging", i),
          kTableBytes,
          vk::BufferUsageFlagBits::eTransferSrc,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
}

bool ComputedSky::follow(const SkyInputs &inputs)
{
    const bool another = baker.follow(inputs);
    if (another) { ++bakedSkies; }
    return another;
}

void ComputedSky::recordUpload(vk::CommandBuffer commandBuffer, uint32_t imageIndex)
{
    const std::span<const float> texels = baker.texels();
    if (imageIndex >= staging.size() || texels.size() != kSkyTableFloats) {
        spdlog::error(
          "ComputedSky: no staging buffer for image {} or no baked sky; the table stays as it was.", imageIndex);
        return;
    }
    // This image's last frame has finished, so nothing reads its staging buffer.
    std::memcpy(staging[imageIndex].getMappedData(), texels.data(), kTableBytes);

    const auto barrier = [&](vk::ImageLayout from,
                           vk::ImageLayout to,
                           vk::PipelineStageFlags2 srcStage,
                           vk::AccessFlags2 srcAccess,
                           vk::PipelineStageFlags2 dstStage,
                           vk::AccessFlags2 dstAccess) {
        recordImageBarrier(
          commandBuffer, buildImageMemoryBarrier(table.getImage(), from, to, srcStage, srcAccess, dstStage, dstAccess));
    };
    // Frames in flight still draw the old sky: the copy waits for them, then overwrites every texel.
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
        vk::Extent3D{ kSkyTableWidth, kSkyTableHeight, 1 } };
    commandBuffer.copyBufferToImage(
      staging[imageIndex].getBuffer(), table.getImage(), vk::ImageLayout::eTransferDstOptimal, region);
    barrier(vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eCopy,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eShaderSampledRead);
}

float ComputedSky::bakedYaw(glm::vec3 lightTravelDirection)
{ return photoSkyYaw(glm::vec3(1.0F, 0.0F, 0.0F), -lightTravelDirection); }

void ComputedSky::cleanUp()
{
    // Idempotent: the destructor calls it again as a safety net.
    if (!device) { return; }
    for (VulkanBuffer &buffer : staging) { buffer.cleanUp(); }
    staging.clear();
    table.cleanUp();
    tableView = nullptr;
    device.reset();
}

}// namespace Kataglyphis
