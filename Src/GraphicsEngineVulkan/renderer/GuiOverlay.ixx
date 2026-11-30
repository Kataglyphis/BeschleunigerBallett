module;

#include <vulkan/vulkan.hpp>

#include <imgui.h>
#include <imgui_impl_vulkan.h>

export module kataglyphis.vulkan.gui_overlay;

import kataglyphis.vulkan.debug;

export namespace Kataglyphis::VulkanRendererInternals {

// What post, or FXAA while it filters, writes last: the acquired swapchain image, or F12's offscreen shot.
struct OutputTarget
{
    vk::Image image{};
    vk::ImageView view{};
    vk::Extent2D extent{};
    // Where the pass leaves it: ePresentSrcKHR for the swapchain, eTransferSrcOptimal for the shot.
    vk::ImageLayout finalLayout = vk::ImageLayout::ePresentSrcKHR;
    bool drawsEditor = true;
};

// Draws the editor into the caller's open pass.
inline void recordGuiOverlay(vk::CommandBuffer commandBuffer)
{
    Kataglyphis::debug::ScopedCmdLabel const gui_label(commandBuffer, "gui", { 0.90F, 0.70F, 0.20F, 1.0F });
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), static_cast<VkCommandBuffer>(commandBuffer));
}

}// namespace Kataglyphis::VulkanRendererInternals
