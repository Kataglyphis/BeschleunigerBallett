module;

#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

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
      uint32_t in_width,
      uint32_t in_height);

    // The depth a stage stops at. Each variant has its own sets: a frame binds the set of the depth it reads.
    // DrawnPath: what the drawn path wrote. ForwardPrepass: SSAO's prepass depth, which the forward pass draws over.
    enum class DepthVariant : uint32_t { DrawnPath, ForwardPrepass };

    // Marches into the half-resolution target when halfResolution is set, else into the full-size output.
    void recordComputeCommands(vk::CommandBuffer &commandBuffer,
      std::span<const vk::DescriptorSet> descriptorSets,
      bool halfResolution,
      DepthVariant variant);

    // Fills the full-size output from the half-resolution march, by depth.
    void recordUpsampleCommands(vk::CommandBuffer &commandBuffer,
      std::span<const vk::DescriptorSet> descriptorSets,
      DepthVariant variant);

    // The depth a variant's sets read, as NDC depth in `layout` at dispatch time.
    void setSceneDepth(vk::ImageView sceneDepthView, vk::ImageLayout layout, DepthVariant variant);

    void shaderHotReload(vk::DescriptorSetLayout sharedLayout);

    // At a new scene extent; released targets stay released.
    void recreateFrameResources(vk::CommandPool commandPool, uint32_t new_width, uint32_t new_height);

    // The full and half-resolution targets exist only while the clouds draw, as Rust's graph declares them only then.
    struct FrameTargets
    {
        std::unique_ptr<Kataglyphis::Texture> output;
        std::unique_ptr<Kataglyphis::Texture> half;
    };
    [[nodiscard]] bool hasFrameTargets() const { return cloudOutputTexture != nullptr; }
    // Rewrites the march's and the upsample's sets, so no frame in flight may still use them.
    void createFrameTargets(vk::CommandPool commandPool);
    // Handed out, so the frames in flight that still read them can finish first.
    [[nodiscard]] FrameTargets takeFrameTargets()
    { return FrameTargets{ std::move(cloudOutputTexture), std::move(cloudHalfTexture) }; }

    void cleanUp();

    // Null while released.
    Kataglyphis::Texture *getCloudOutputTexture() const { return cloudOutputTexture.get(); }
    Kataglyphis::Texture *getCloudHalfTexture() const { return cloudHalfTexture.get(); }

    ~Clouds() { cleanUp(); }

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    std::unique_ptr<Kataglyphis::Texture> cloudNoiseTexture;
    std::unique_ptr<Kataglyphis::Texture> cloudOutputTexture;
    std::unique_ptr<Kataglyphis::Texture> cloudHalfTexture;

    DescriptorSetGroup cloudDescriptors;
    DescriptorSetGroup noiseDescriptors;

    vk::Pipeline noiseComputePipeline;
    vk::PipelineLayout noisePipelineLayout;

    vk::Pipeline cloudComputePipeline;
    vk::PipelineLayout cloudPipelineLayout;

    vk::Pipeline upsampleComputePipeline;
    vk::PipelineLayout upsamplePipelineLayout;

    uint32_t width{ 1920 };
    uint32_t height{ 1080 };

    void createTextures(vk::CommandPool commandPool);
    void createFrameTextures(vk::CommandPool commandPool);
    void writeFrameTextureDescriptors();
    void createDescriptorSets();
    void createComputePipelines(vk::DescriptorSetLayout sharedLayout);
    void dispatchNoiseGeneration(vk::CommandPool commandPool);// Run once during init

    std::unique_ptr<Kataglyphis::Texture> createStorageTexture(vk::CommandPool commandPool,
      const char *name,
      uint32_t w,
      uint32_t h,
      uint32_t depth,
      vk::ImageType type,
      vk::ImageViewType viewType);
};
}// namespace Kataglyphis