module;

#include <cstdint>
#include <memory>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.depth_resolve_pass;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's depth_resolve.slang: a pixel's nearest sample as its depth, for whatever reads one depth a pixel.
class DepthResolvePass
{
  public:
    // The farthest sample's depth and the share of samples nearer to it, for the clouds behind a silhouette.
    static constexpr vk::Format kSpreadFormat = vk::Format::eR32G32Sfloat;

    DepthResolvePass();

    DepthResolvePass(const DepthResolvePass &) = delete;
    DepthResolvePass &operator=(const DepthResolvePass &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, vk::Format in_depth_format, uint32_t imageCount);
    // A new image count comes after a drain, so no frame in flight uses the sets this replaces.
    void recreateFrameResources(uint32_t imageCount);
    void shaderHotReload();

    // `samples` in eShaderReadOnlyOptimal; leaves both targets there for fragment and compute shaders.
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::ImageView samples,
      vk::Extent2D extent,
      Kataglyphis::Texture &depth,
      Kataglyphis::Texture &spread);

    void cleanUp();

    ~DepthResolvePass();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format depthFormat{ vk::Format::eUndefined };
    // One set a swapchain image, written as it records: a new render scale replaces the samples between two frames.
    DescriptorSetGroup descriptors;
    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline pipeline{};

    void createSets(uint32_t imageCount);
    void createPipeline();
};

}// namespace Kataglyphis::VulkanRendererInternals
