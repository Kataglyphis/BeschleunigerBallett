module;

#include <memory>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.fog_stage;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// The share of the sun's light that reaches the fog over the whole view, from the shadow maps, before the main pass.
class FogStage
{
  public:
    FogStage() = default;

    FogStage(const FogStage &) = delete;
    FogStage &operator=(const FogStage &) = delete;

    // The pool records the images' one-off transitions.
    void init(const std::shared_ptr<VulkanDevice> &in_device,
      vk::CommandPool commandPool,
      vk::DescriptorSetLayout sharedLayout);
    void shaderHotReload(vk::DescriptorSetLayout sharedLayout);

    // Made for the first frame something shadows the fog in, and kept: its size follows no window.
    [[nodiscard]] bool hasVolume() const { return volume != nullptr; }
    void createVolume(vk::CommandPool commandPool);
    // What the passes bind, in eGeneral: without a volume a single texel, which none of them reads.
    [[nodiscard]] Kataglyphis::Texture &boundVolume() const { return volume != nullptr ? *volume : *placeholder; }

    // `sharedSet` holds the frame's scene uniforms, its cascades and the clouds' shadow.
    void recordCommands(vk::CommandBuffer commandBuffer, vk::DescriptorSet sharedSet) const;

    void cleanUp();

    ~FogStage() { cleanUp(); }

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    std::unique_ptr<Kataglyphis::Texture> volume;
    std::unique_ptr<Kataglyphis::Texture> placeholder;
    // One set, written with the volume and never again.
    DescriptorSetGroup descriptors;

    vk::Pipeline pipeline{};
    vk::PipelineLayout pipelineLayout{};

    void createPipeline(vk::DescriptorSetLayout sharedLayout);
};

}// namespace Kataglyphis::VulkanRendererInternals
