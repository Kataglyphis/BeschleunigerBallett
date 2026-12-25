module;

#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"
#include "scene/atmospheric_effects/clouds/CloudShadowKey.hpp"

export module kataglyphis.vulkan.clouds;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.descriptor_set_group;

export namespace Kataglyphis {
class Clouds
{
  public:
    Clouds() = default;

    Clouds(const Clouds &) = delete;
    Clouds &operator=(const Clouds &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device,
      vk::CommandPool commandPool,
      vk::DescriptorSetLayout sharedLayout,
      vk::Extent2D sceneExtent,
      uint32_t in_imageCount);

    // The depth the drawn scene left, as NDC depth in `layout` at dispatch time: where the march stops.
    struct SceneDepth
    {
        vk::ImageView view;
        vk::ImageLayout layout;
        // How far a multisampled path's samples lie apart (DepthResolvePass); none when a pixel has one depth.
        vk::ImageView spread{};
    };

    // Marches into the half-resolution target while it exists, else into the full-size output.
    void recordComputeCommands(vk::CommandBuffer &commandBuffer,
      std::span<const vk::DescriptorSet> descriptorSets,
      uint32_t imageIndex,
      const SceneDepth &depth);

    // Fills the full-size output from the half-resolution march, by depth.
    void recordUpsampleCommands(vk::CommandBuffer &commandBuffer,
      std::span<const vk::DescriptorSet> descriptorSets,
      uint32_t imageIndex,
      const SceneDepth &depth);

    // Bakes the clouds' optical depth towards the sun into the shadow map, in eGeneral, and notes what it recorded.
    void recordShadowBakeCommands(vk::CommandBuffer &commandBuffer,
      std::span<const vk::DescriptorSet> descriptorSets,
      const CloudShadowKey &key);
    // False while the map already holds a submitted bake of exactly these clouds and this sun.
    [[nodiscard]] bool shadowBakeNeeded(const CloudShadowKey &key) const { return shadowBakes.needed(key); }
    // The frame's command buffer reached the queue, so its recorded bake is what the map holds.
    void shadowBakeSubmitted() { shadowBakes.submitted(); }
    // A command buffer that never reaches the queue leaves the map as it was.
    void shadowBakeDropped() { shadowBakes.dropped(); }

    void shaderHotReload(vk::DescriptorSetLayout sharedLayout);

    // At a new scene extent or image count; released targets stay released.
    void recreateFrameResources(const RetireSink &retire,
      vk::CommandBuffer commandBuffer,
      vk::Extent2D sceneExtent,
      uint32_t new_imageCount);

    // The output exists while the clouds draw, the half-resolution target while they march at half, as Rust's graph.
    // `commandBuffer` takes their first layout.
    void createOutput(vk::CommandBuffer commandBuffer);
    void createHalfTarget(vk::CommandBuffer commandBuffer);
    // Handed out, so the frames in flight that still read them can finish first.
    [[nodiscard]] std::unique_ptr<Kataglyphis::Texture> takeOutput() { return std::move(cloudOutputTexture); }
    [[nodiscard]] std::unique_ptr<Kataglyphis::Texture> takeHalfTarget() { return std::move(cloudHalfTexture); }

    void cleanUp();

    // Null while released.
    Kataglyphis::Texture *getCloudOutputTexture() const { return cloudOutputTexture.get(); }
    Kataglyphis::Texture *getCloudHalfTexture() const { return cloudHalfTexture.get(); }
    // Lives as long as the clouds, in eGeneral, so the shared sets bind it once whether or not the clouds draw.
    Kataglyphis::Texture *getCloudShadowTexture() const { return cloudShadowTexture.get(); }

    ~Clouds() { cleanUp(); }

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    std::unique_ptr<Kataglyphis::Texture> cloudNoiseTexture;
    std::unique_ptr<Kataglyphis::Texture> cloudOutputTexture;
    std::unique_ptr<Kataglyphis::Texture> cloudHalfTexture;
    std::unique_ptr<Kataglyphis::Texture> cloudShadowTexture;
    CloudShadowBakes shadowBakes;

    DescriptorSetGroup cloudDescriptors;
    DescriptorSetGroup noiseDescriptors;
    DescriptorSetGroup shadowDescriptors;

    vk::Pipeline noiseComputePipeline;
    vk::PipelineLayout noisePipelineLayout;

    vk::Pipeline cloudComputePipeline;
    vk::PipelineLayout cloudPipelineLayout;

    vk::Pipeline upsampleComputePipeline;
    vk::PipelineLayout upsamplePipelineLayout;

    vk::Pipeline shadowComputePipeline;
    vk::PipelineLayout shadowPipelineLayout;

    vk::Extent2D extent{};
    uint32_t imageCount{ 0 };

    void createTextures(vk::CommandPool commandPool);
    // The image's own set, written for this frame: its last frame is done, so nothing in flight binds it.
    [[nodiscard]] vk::DescriptorSet
      writeFrameSet(uint32_t imageIndex, uint32_t stage, const SceneDepth &depth, vk::ImageView target);
    void createFrameSets();
    void createDescriptorSets();
    void createComputePipelines(vk::DescriptorSetLayout sharedLayout);
    void dispatchNoiseGeneration(vk::CommandPool commandPool);// Run once during init
};
}// namespace Kataglyphis