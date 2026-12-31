module;

#include <cstdint>
#include <memory>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"
#include "renderer/Particles.hpp"

export module kataglyphis.vulkan.particle_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;

export namespace Kataglyphis::VulkanRendererInternals {

// What the sprites read of the finished picture and draw over.
struct ParticlePictures
{
    // Sampled before and after it.
    vk::Image picture{};
    vk::ImageView pictureView{};
    vk::Extent2D extent{};
    // The scene's depth, readable by the fragment shader in `depthLayout`.
    vk::ImageView depthView{};
    vk::ImageLayout depthLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    // The fog's shadows, readable by the vertex shader in GENERAL.
    vk::ImageView fogView{};
    vk::Sampler fogSampler{};
};

// OxidANT's particles: one step for every slot, the sort, and one indirect draw over the picture. Nothing is made before
// the first frame with an emitter, and the buffers go with the last one.
class ParticleStage
{
  public:
    ParticleStage();

    ParticleStage(const ParticleStage &) = delete;
    ParticleStage &operator=(const ParticleStage &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, vk::Format pictureFormat, std::uint32_t swapchainImages);
    // For a swapchain with another number of images, once their last frames are done; the living go on.
    void recreateFrameResources(std::uint32_t swapchainImages);
    // The next frame with an emitter makes the pipelines anew; the living go on.
    void shaderHotReload();

    // The image's next frame: the step since the last submitted one, and how it is seen. The GPU must be done with the
    // image's last frame. Without an emitter it lets the buffers go.
    void prepare(std::uint32_t imageIndex,
      const ParticleSettings &settings,
      const ParticleView &seen,
      const RetireSink &retire);

    // Simulates, sorts and draws what prepare() laid out for the image.
    void recordCommands(vk::CommandBuffer commandBuffer, std::uint32_t imageIndex, const ParticlePictures &pictures);
    // The recorded step happens; one of a dropped frame is the next frame's again.
    void frameSubmitted();
    void frameDropped() { recorded = false; }

    [[nodiscard]] vk::DeviceSize bufferBytes() const;

    void cleanUp();

    ~ParticleStage();

  private:
    // One layout of emitters; a new one holds nobody once its slots are zeroed.
    struct Pool
    {
        VulkanBuffer slots;
        VulkanBuffer order;
        VulkanBuffer drawArgs;
        // Every dispatch of the sort, each at its own dynamic offset.
        VulkanBuffer sortUniforms;
        std::vector<ParticleSortDispatch> sort;
        vk::DeviceSize sortStride = 0;
        std::uint32_t slotCount = 0;
        std::uint32_t places = 0;
        vk::DeviceSize bytes = 0;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format picture_format{ vk::Format::eUndefined };
    std::uint32_t imageCount{ 0 };
    ParticleClock clock;
    ParticleStep step{};
    bool recorded{ false };
    std::unique_ptr<Pool> pool;
    // One a swapchain image, beside the pool.
    std::vector<VulkanBuffer> frames;

    DescriptorSetGroup simulateSets;
    DescriptorSetGroup spriteSets;
    vk::PipelineLayout simulateLayout{};
    vk::Pipeline simulate{};
    vk::PipelineLayout sortLayout{};
    vk::Pipeline sort{};
    vk::PipelineLayout sortLocalLayout{};
    vk::Pipeline sortLocal{};
    vk::PipelineLayout spriteLayout{};
    vk::Pipeline sprites{};

    void createSets();
    void createPipelines();
    void destroyPipelines();
    [[nodiscard]] std::unique_ptr<Pool> createPool() const;
    void writeSets(std::uint32_t imageIndex, const ParticlePictures &pictures);
    void recordSimulation(vk::CommandBuffer commandBuffer, std::uint32_t imageIndex);
    void recordSprites(vk::CommandBuffer commandBuffer, std::uint32_t imageIndex, const ParticlePictures &pictures);
};

}// namespace Kataglyphis::VulkanRendererInternals
