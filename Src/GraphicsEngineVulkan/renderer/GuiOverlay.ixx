module;

#include <vulkan/vulkan.hpp>

#include <imgui.h>
#include <imgui_impl_vulkan.h>

#include "common/FrameSubmitHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/ViewportHelper.hpp"

export module kataglyphis.vulkan.gui_overlay;

import kataglyphis.vulkan.debug;

export namespace Kataglyphis::VulkanRendererInternals {

// The line round the picked part, which goes below the editor in its pass; without a pipeline there is none.
struct OutlineDraw
{
    vk::Pipeline pipeline{};
    vk::PipelineLayout layout{};
    vk::DescriptorSet set{};
    vk::Rect2D pixels{};
};

// What a frame's last passes write: the acquired swapchain image, F12's offscreen shot, or an HDR surface's pictures.
struct OutputTarget
{
    vk::Image image{};
    vk::ImageView view{};
    vk::Extent2D extent{};
    vk::Format format = vk::Format::eUndefined;
    // The first pass on it waits for this: the submit's wait stage on the acquire semaphore, unless a shader read it.
    vk::PipelineStageFlags2 firstWait = Kataglyphis::kSwapchainAcquireWaitStage;
    // Where the pass leaves it: ePresentSrcKHR for the swapchain, eTransferSrcOptimal for the shot; else it is sampled.
    vk::ImageLayout finalLayout = vk::ImageLayout::ePresentSrcKHR;
    bool drawsEditor = true;
    OutlineDraw outline{};
};

// UNDEFINED: the pass writes every pixel, or clears them.
inline void recordOutputTakeover(vk::CommandBuffer commandBuffer, const OutputTarget &output)
{
    Kataglyphis::recordImageBarrier(commandBuffer,
      Kataglyphis::buildImageMemoryBarrier(output.image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eColorAttachmentOptimal,
        output.firstWait,
        vk::AccessFlagBits2::eNone,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite));
}

inline void recordOutputHandover(vk::CommandBuffer commandBuffer, const OutputTarget &output)
{
    const bool sampled = output.finalLayout == vk::ImageLayout::eShaderReadOnlyOptimal;
    // Colour output as the destination of the others, not none: a frame capture's barrier chains from it.
    Kataglyphis::recordImageBarrier(commandBuffer,
      Kataglyphis::buildImageMemoryBarrier(output.image,
        vk::ImageLayout::eColorAttachmentOptimal,
        output.finalLayout,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        sampled ? vk::PipelineStageFlagBits2::eFragmentShader : vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        sampled ? vk::AccessFlagBits2::eShaderSampledRead : vk::AccessFlagBits2::eNone));
}

// Draws the outline and the editor over it into the caller's open pass.
inline void recordGuiOverlay(vk::CommandBuffer commandBuffer, const OutputTarget &output)
{
    if (const OutlineDraw &outline = output.outline; outline.pipeline) {
        Kataglyphis::debug::ScopedCmdLabel const outline_label(commandBuffer, "outline", { 0.42F, 0.94F, 0.68F, 1.0F });
        commandBuffer.setViewport(0, Kataglyphis::fullExtentViewport(output.extent));
        commandBuffer.setScissor(0, outline.pixels);
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, outline.pipeline);
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eGraphics, outline.layout, 0, 1, &outline.set, 0, nullptr);
        commandBuffer.draw(3, 1, 0, 0);
    }
    Kataglyphis::debug::ScopedCmdLabel const gui_label(commandBuffer, "gui", { 0.90F, 0.70F, 0.20F, 1.0F });
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), static_cast<VkCommandBuffer>(commandBuffer));
}

}// namespace Kataglyphis::VulkanRendererInternals
