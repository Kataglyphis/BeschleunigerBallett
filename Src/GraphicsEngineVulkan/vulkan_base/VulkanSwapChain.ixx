module;
#include <memory>

#include <vector>
#include <vulkan/vulkan.hpp>

#include "vulkan_base/DisplayHdr.hpp"

export module kataglyphis.vulkan.swapchain;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.window;

export namespace Kataglyphis {
class VulkanSwapChain
{
  public:
    VulkanSwapChain();
    // Moved into the renderer built on it, before anything takes its address.
    VulkanSwapChain(VulkanSwapChain &&) noexcept = default;
    VulkanSwapChain &operator=(VulkanSwapChain &&) = delete;
    VulkanSwapChain(const VulkanSwapChain &) = delete;
    VulkanSwapChain &operator=(const VulkanSwapChain &) = delete;

    // As initVulkanContext, but a surface that refuses the swapchain leaves this one empty and says so.
    [[nodiscard]] vk::Result create(const std::shared_ptr<VulkanDevice> &in_device,
      Kataglyphis::Frontend::Window *frontend_window,
      const vk::SurfaceKHR &surface,
      bool vsync,
      bool hdr,
      const vk::SwapchainKHR &oldSwapchain = nullptr);

    void initVulkanContext(const std::shared_ptr<VulkanDevice> &in_device,
      Kataglyphis::Frontend::Window *window,
      const vk::SurfaceKHR &surface,
      bool vsync,
      bool hdr,
      const vk::SwapchainKHR &oldSwapchain = nullptr);

    void recreate(const std::shared_ptr<VulkanDevice> &in_device, const vk::SurfaceKHR &surface, bool vsync, bool hdr);

    const vk::SwapchainKHR &getSwapChain() const { return swapchain; };
    uint32_t getNumberSwapChainImages() const { return static_cast<uint32_t>(swap_chain_images.size()); };
    const vk::Extent2D &getSwapChainExtent() const { return swap_chain_extent; };
    const vk::Format &getSwapChainFormat() const { return swap_chain_image_format; };
    // What an SDR chain on this surface has: the editor's format and the screenshots', whatever the chain shows.
    vk::Format getSdrFormat() const { return sdr_format; };
    // Whether the surface takes HDR colours, and whether the chain was asked for them; one without them stays SDR.
    bool offersHdr() const { return hdr_offered; };
    bool hdrRequested() const { return hdr_requested; };
    // The window hangs on an HDR display now and did not when the chain was made, or the other way round.
    [[nodiscard]] bool displayChanged();
    // What the chain was created for; the mode is what the surface granted (Fifo when nothing uncapped was offered).
    bool vsyncRequested() const { return vsync_requested; };
    vk::PresentModeKHR getPresentMode() const { return present_mode; };
    Texture &getSwapChainImage(uint32_t index) { return swap_chain_images[index]; };
    // True when the surface advertised eTransferSrc among its supported usage
    // flags and the swapchain was therefore created with it. Only then may a
    // swapchain image be used as the source of a copy (frame capture).
    bool supportsTransferSrc() const { return transfer_src_supported; };

    void cleanUp();

    ~VulkanSwapChain();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    Kataglyphis::Frontend::Window *window{ nullptr };

    vk::SwapchainKHR swapchain{};

    std::vector<Texture> swap_chain_images;
    vk::Format swap_chain_image_format{ vk::Format::eB8G8R8A8Unorm };
    vk::Extent2D swap_chain_extent{ 0, 0 };
    bool transfer_src_supported{ false };
    bool vsync_requested{ true };
    vk::Format sdr_format{ vk::Format::eB8G8R8A8Unorm };
    bool hdr_offered{ false };
    bool hdr_requested{ false };
    DisplayHdr display;
    bool display_shows_hdr{ true };
    vk::PresentModeKHR present_mode{ vk::PresentModeKHR::eFifo };

    // Destroys the per-image views without touching the swapchain handle, so
    // recreate() can keep the old swapchain as the oldSwapchain handoff.
    void destroyImageViews();
};
}// namespace Kataglyphis
