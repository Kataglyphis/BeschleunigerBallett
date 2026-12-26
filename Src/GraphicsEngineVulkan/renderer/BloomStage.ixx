module;

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"

export module kataglyphis.vulkan.bloom_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.swapchain;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// The half extent bloom and SSAO draw at, rounded down as OxidANT's post_half, never below one texel.
constexpr vk::Extent2D postHalfExtent(vk::Extent2D extent)
{
    return vk::Extent2D{ extent.width / 2U > 0U ? extent.width / 2U : 1U,
        extent.height / 2U > 0U ? extent.height / 2U : 1U };
}

// Clears `images` to `color` and leaves them for fragment reads, before any pass writes them.
void recordClearToShaderRead(vk::CommandBuffer commandBuffer,
  std::span<const vk::Image> images,
  vk::ClearColorValue color);
// The same through a submit of its own, which it waits for.
void clearToShaderRead(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  std::span<const vk::Image> images,
  vk::ClearColorValue color);

// OxidANT's bloom.slang at half resolution: a bright pass, then a separable 9-tap Gaussian through two RGBA16F targets.
class BloomStage
{
  public:
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;

    BloomStage();

    BloomStage(const BloomStage &) = delete;
    BloomStage &operator=(const BloomStage &) = delete;

    // `commandBuffer` takes the clear that leaves both targets sampleable and black before any frame blooms.
    void init(const std::shared_ptr<VulkanDevice> &in_device,
      VulkanSwapChain *swap_chain,
      vk::CommandBuffer commandBuffer,
      vk::Extent2D pictureExtent,
      vk::Buffer in_exposure);
    // The targets at half the picture's extent, the bright pass's sets and buffers at the swapchain's image count.
    void recreateFrameResources(const RetireSink &retire, vk::CommandBuffer commandBuffer, vk::Extent2D pictureExtent);
    // The bright pass's inputs for one swapchain image, whose last frame must be done: the HDR target and the clouds.
    void bindInputs(uint32_t imageIndex, vk::ImageView hdrView, vk::ImageView cloudView, vk::ImageLayout cloudLayout);
    void shaderHotReload();

    // Leaves the blurred result in eShaderReadOnlyOptimal for post's fragment shader.
    void recordCommands(vk::CommandBuffer commandBuffer, uint32_t imageIndex, bool cloudsEnabled);

    // Post samples it every frame; until a frame blooms it is black.
    [[nodiscard]] Kataglyphis::Texture &getOutput() { return *output; }
    [[nodiscard]] vk::Sampler getSampler() const { return sampler; }
    [[nodiscard]] vk::Extent2D getExtent() const { return extent; }
    // Both half-resolution targets, for the scene-target footprint.
    [[nodiscard]] std::array<Kataglyphis::Texture *, 2> targetTextures() const
    { return { output.get(), scratch.get() }; }

    void cleanUp();

    ~BloomStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    VulkanSwapChain *vulkanSwapChain{ nullptr };

    vk::Extent2D extent{};
    uint32_t imageCount{ 0 };
    // The exposure stage's, one for good.
    vk::Buffer exposure{};
    std::unique_ptr<Kataglyphis::Texture> output{};
    std::unique_ptr<Kataglyphis::Texture> scratch{};
    std::vector<VulkanBuffer> uniforms{};
    vk::Sampler sampler{};
    // One bright-pass set per swapchain image, then the horizontal and the vertical blur's.
    DescriptorSetGroup descriptors;

    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline brightPipeline{};
    vk::Pipeline blurHorizontalPipeline{};
    vk::Pipeline blurVerticalPipeline{};

    void createFrameResources(vk::CommandBuffer commandBuffer, vk::Extent2D pictureExtent);
    void releaseFrameResources();
    void createPipelines();
    void destroyPipelines();
    void recordFullscreen(vk::CommandBuffer commandBuffer,
      vk::Pipeline pipeline,
      vk::DescriptorSet set,
      Kataglyphis::Texture &target);
    [[nodiscard]] bool ready(uint32_t imageIndex) const;
};

}// namespace Kataglyphis::VulkanRendererInternals
