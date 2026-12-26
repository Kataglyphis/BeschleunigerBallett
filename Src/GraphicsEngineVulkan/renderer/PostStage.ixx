module;

#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.post_stage;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {
// What post applies to one frame, PushConstantPost's fields.
struct PostFrameSettings
{
    bool cloudsEnabled = false;
    float bloomStrength = 0.0F;
    // A render scale sized the scene targets apart from the swapchain, so post filters them up.
    bool sceneScaled = false;
    // tonemappers.slang's TONEMAPPER_*.
    std::uint32_t tonemapper = 0;
    bool dither = false;
    // A debug view's codes: encoded for the display and nothing else.
    bool plain = false;
    // The bound colour table's colours a side, 0 for none, and how much of its grade shows.
    std::uint32_t tableSize = 0;
    float tableStrength = 0.0F;
    // An HDR output's brightest, in paper whites; 0 on an SDR one.
    float peak = 0.0F;
};

class PostStage
{
  public:
    PostStage();

    PostStage(const PostStage &) = delete;
    PostStage &operator=(const PostStage &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device,
      vk::Format in_sdr_format,
      std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);

    void shaderHotReload(std::span<const vk::DescriptorSetLayout> descriptor_set_layouts);

    vk::Sampler &getOffscreenSampler() { return offscreenTextureSampler; };

    // The tonemapped scene into the output (the editor over it, then its final layout), or into fxaaInput for sampling.
    void recordCommands(vk::CommandBuffer &commandBuffer,
      const OutputTarget &output,
      std::span<const vk::DescriptorSet> descriptorSets,
      const PostFrameSettings &settings,
      Kataglyphis::Texture *fxaaInput = nullptr);
    void cleanUp();

    ~PostStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format sdr_format{ vk::Format::eUndefined };

    vk::Sampler offscreenTextureSampler{};
    void createOffscreenTextureSampler();

    vk::PushConstantRange push_constant_range{ vk::ShaderStageFlagBits::eAll, 0, 0 };
    vk::Pipeline graphics_pipeline{};
    // Built the first frame an HDR output needs it.
    vk::Pipeline hdr_pipeline{};
    vk::PipelineLayout pipeline_layout{};

    void createPushConstantRange();
    void createGraphicsPipeline(std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);
    void destroyPipelines();
    [[nodiscard]] vk::Pipeline createPipeline(vk::Format format);
    [[nodiscard]] vk::Pipeline pipelineFor(vk::Format format);
};
}// namespace Kataglyphis::VulkanRendererInternals