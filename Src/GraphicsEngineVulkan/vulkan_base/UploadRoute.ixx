module;

#include "common/ImageBarrierHelper.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.upload_route;

export namespace Kataglyphis {

/// What the upload family's choice reads of one queue family.
struct QueueFamilyShape
{
    vk::QueueFlags flags;
    std::uint32_t queueCount = 0;
    vk::Extent3D minImageTransferGranularity;
};

/// The family that copies a model's uploads beside the graphics queue: a transfer-only one first, its DMA engine
/// idle otherwise, then a compute one without graphics. Either must copy single texels, as a chain's tail is 1x1.
/// None, as on llvmpipe's one family, leaves the uploads on the graphics queue.
inline auto pickUploadFamily(std::span<const QueueFamilyShape> families, std::uint32_t graphicsFamily)
  -> std::optional<std::uint32_t>
{
    std::optional<std::uint32_t> compute_family;
    for (std::uint32_t index = 0; index < families.size(); ++index) {
        const QueueFamilyShape &family = families[index];
        const vk::Extent3D granularity = family.minImageTransferGranularity;
        if (index == graphicsFamily || family.queueCount == 0 || (family.flags & vk::QueueFlagBits::eGraphics)
            || granularity != vk::Extent3D{ 1, 1, 1 }) {
            continue;
        }
        if (family.flags & vk::QueueFlagBits::eCompute) {
            if (!compute_family) { compute_family = index; }
            continue;
        }
        if (family.flags & vk::QueueFlagBits::eTransfer) { return index; }
    }
    return compute_family;
}

/// Which family copies a fill and which reads it; the two differ only when uploads run on their own family.
struct UploadOwnership
{
    std::uint32_t uploadFamily = 0;
    std::uint32_t graphicsFamily = 0;

    [[nodiscard]] constexpr bool transfers() const { return uploadFamily != graphicsFamily; }
};

/// Which queue copies a fill.
enum class UploadRouteKind : std::uint8_t { TransferFamily, ComputeFamily, GraphicsQueue };

/// `uploadFlags` are the upload family's; a family pickUploadFamily chose without compute is a transfer-only one.
inline auto uploadRouteKind(const UploadOwnership &ownership, vk::QueueFlags uploadFlags) -> UploadRouteKind
{
    if (!ownership.transfers()) { return UploadRouteKind::GraphicsQueue; }
    return (uploadFlags & vk::QueueFlagBits::eCompute) ? UploadRouteKind::ComputeFamily
                                                       : UploadRouteKind::TransferFamily;
}

/// The startup line a GPU host reads to confirm which route its uploads take.
inline auto uploadRouteLine(UploadRouteKind route, const UploadOwnership &ownership) -> std::string
{
    const char *where = "the graphics queue";
    if (route == UploadRouteKind::TransferFamily) {
        where = "a transfer-only queue family, released to the graphics queue";
    } else if (route == UploadRouteKind::ComputeFamily) {
        where = "a compute queue family without graphics, released to the graphics queue";
    }
    return std::format("Uploads run on {}: upload queue family {}, graphics queue family {}.",
      where,
      ownership.uploadFamily,
      ownership.graphicsFamily);
}

/// The graphics queue's wait for a fill and its acquire share this stage, so the acquire runs after the wait.
inline constexpr vk::PipelineStageFlags2 kUploadAcquireStage = vk::PipelineStageFlagBits2::eAllCommands;

struct UploadedImage
{
    vk::Image image;
    std::uint32_t levels = 1;
};

/// A global barrier's scopes, which recordMemoryBarrier records.
struct UploadMemoryHandOver
{
    vk::PipelineStageFlags2 srcStage;
    vk::AccessFlags2 srcAccess;
    vk::PipelineStageFlags2 dstStage;
    vk::AccessFlags2 dstAccess;
};

/// The barriers one side of a fill records.
struct UploadHandOver
{
    std::vector<vk::ImageMemoryBarrier2> images;
    std::vector<vk::BufferMemoryBarrier2> buffers;
    std::optional<UploadMemoryHandOver> memory;

    [[nodiscard]] bool empty() const { return images.empty() && buffers.empty() && !memory.has_value(); }
};

namespace upload_detail {
    inline auto imageBarrier(const UploadedImage &uploaded,
      vk::PipelineStageFlags2 srcStage,
      vk::AccessFlags2 srcAccess,
      vk::PipelineStageFlags2 dstStage,
      vk::AccessFlags2 dstAccess,
      std::uint32_t srcFamily,
      std::uint32_t dstFamily) -> vk::ImageMemoryBarrier2
    {
        return vk::ImageMemoryBarrier2{ srcStage,
            srcAccess,
            dstStage,
            dstAccess,
            vk::ImageLayout::eTransferDstOptimal,
            vk::ImageLayout::eShaderReadOnlyOptimal,
            srcFamily,
            dstFamily,
            uploaded.image,
            vk::ImageSubresourceRange{ vk::ImageAspectFlagBits::eColor, 0, uploaded.levels, 0, 1 } };
    }
}// namespace upload_detail

/// Closes a fill on the queue that copied it. Each image leaves TRANSFER_DST for SHADER_READ_ONLY; across families
/// every image and buffer is released to the graphics family, else one memory barrier hands the buffers' copies to
/// every later reader on that queue.
inline auto uploadRelease(std::span<const UploadedImage> images,
  std::span<const vk::Buffer> buffers,
  const UploadOwnership &ownership) -> UploadHandOver
{
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    UploadHandOver hand_over;
    const bool transfers = ownership.transfers();
    const std::uint32_t src_family = transfers ? ownership.uploadFamily : vk::QueueFamilyIgnored;
    const std::uint32_t dst_family = transfers ? ownership.graphicsFamily : vk::QueueFamilyIgnored;
    // A release's destination scope is the other queue's, which its acquire states.
    const vk::PipelineStageFlags2 dst_stage = transfers ? vk::PipelineStageFlags2{} : Stage::eAllCommands;
    const vk::AccessFlags2 dst_access = transfers ? vk::AccessFlags2{} : Access::eMemoryRead;
    for (const UploadedImage &uploaded : images) {
        hand_over.images.push_back(upload_detail::imageBarrier(
          uploaded, Stage::eTransfer, Access::eTransferWrite, dst_stage, dst_access, src_family, dst_family));
    }
    if (transfers) {
        for (const vk::Buffer buffer : buffers) {
            hand_over.buffers.push_back(vk::BufferMemoryBarrier2{ Stage::eTransfer,
              Access::eTransferWrite,
              dst_stage,
              dst_access,
              src_family,
              dst_family,
              buffer,
              0,
              vk::WholeSize });
        }
    } else if (!buffers.empty()) {
        hand_over.memory = UploadMemoryHandOver{ Stage::eTransfer, Access::eTransferWrite, dst_stage, dst_access };
    }
    return hand_over;
}

/// Opens a fill on the graphics queue after its wait. Across families these are uploadRelease's acquires, with the
/// same layouts; on one family a memory barrier alone, which orders every later command on the queue after the wait.
inline auto uploadAcquire(std::span<const UploadedImage> images,
  std::span<const vk::Buffer> buffers,
  const UploadOwnership &ownership) -> UploadHandOver
{
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    UploadHandOver hand_over;
    if (!ownership.transfers()) {
        if (!images.empty() || !buffers.empty()) {
            hand_over.memory =
              UploadMemoryHandOver{ kUploadAcquireStage, vk::AccessFlags2{}, Stage::eAllCommands, Access::eMemoryRead };
        }
        return hand_over;
    }
    for (const UploadedImage &uploaded : images) {
        hand_over.images.push_back(upload_detail::imageBarrier(uploaded,
          kUploadAcquireStage,
          vk::AccessFlags2{},
          Stage::eAllCommands,
          Access::eMemoryRead,
          ownership.uploadFamily,
          ownership.graphicsFamily));
    }
    for (const vk::Buffer buffer : buffers) {
        hand_over.buffers.push_back(vk::BufferMemoryBarrier2{ kUploadAcquireStage,
          vk::AccessFlags2{},
          Stage::eAllCommands,
          Access::eMemoryRead,
          ownership.uploadFamily,
          ownership.graphicsFamily,
          buffer,
          0,
          vk::WholeSize });
    }
    return hand_over;
}

inline void recordHandOver(vk::CommandBuffer commandBuffer, const UploadHandOver &hand_over)
{
    if (const std::optional<UploadMemoryHandOver> &memory = hand_over.memory) {
        recordMemoryBarrier(commandBuffer, memory->srcStage, memory->srcAccess, memory->dstStage, memory->dstAccess);
    }
    if (hand_over.images.empty() && hand_over.buffers.empty()) { return; }
    vk::DependencyInfo dependency_info{};
    dependency_info.bufferMemoryBarrierCount = static_cast<std::uint32_t>(hand_over.buffers.size());
    dependency_info.pBufferMemoryBarriers = hand_over.buffers.data();
    dependency_info.imageMemoryBarrierCount = static_cast<std::uint32_t>(hand_over.images.size());
    dependency_info.pImageMemoryBarriers = hand_over.images.data();
    commandBuffer.pipelineBarrier2(dependency_info);
}

}// namespace Kataglyphis
