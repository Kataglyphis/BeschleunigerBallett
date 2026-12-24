module;

#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include <vulkan/vulkan.hpp>

#include <glm/glm.hpp>

#include "renderer/DenoiseView.hpp"
#include "renderer/FrameRetireQueue.hpp"

export module kataglyphis.vulkan.denoise_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;

export namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's denoise_passes.slang between the path tracer's mean and the HDR target, which takes the denoised picture.
class DenoiseStage
{
  public:
    // What the path tracer writes and what the passes keep, for one extent; empty while nothing is denoised.
    struct Pictures
    {
        vk::Extent2D extent{};
        // The mean with the depth, then the first hits' albedo and their normals, a moment of the light behind each.
        VulkanBuffer traced;
        // What the last view found and what this one does, in turns.
        std::array<VulkanBuffer, 2> views;
        std::array<VulkanBuffer, 2> lights;
        DenoiseView view;
    };

    DenoiseStage();

    DenoiseStage(const DenoiseStage &) = delete;
    DenoiseStage &operator=(const DenoiseStage &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t swapchainImages);
    // Sets and uniforms per swapchain image, and pictures of the new extent where there are any.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D extent, uint32_t swapchainImages);
    void shaderHotReload();

    // Whether the device binds a picture's buffers whole; without them the raw mean shows.
    [[nodiscard]] bool fits(vk::Extent2D extent) const;
    [[nodiscard]] bool hasTargets() const { return pictures.extent.width > 0; }
    void createTargets(vk::Extent2D extent);
    // Handed out, so the frames in flight that still use them can finish first, or a screenshot can draw meanwhile.
    [[nodiscard]] Pictures takePictures();
    void givePictures(Pictures &&taken) { pictures = std::move(taken); }
    [[nodiscard]] vk::DeviceSize targetBytes() const;
    // What the path tracer's set binds; a few unused bytes while nothing is denoised.
    [[nodiscard]] vk::Buffer tracedBuffer() const
    { return hasTargets() ? pictures.traced.getBuffer() : unused.getBuffer(); }

    // A mean starts over; `onlyTheCamera` when nothing else changed since the last one, which held `samples`.
    void startMean(const glm::mat4 &viewProjection, bool onlyTheCamera, uint64_t samples)
    { pictures.view.start(viewProjection, onlyTheCamera, samples); }
    // PathTracingFrame::denoise: 0 while nothing is denoised.
    [[nodiscard]] uint32_t stream() const { return hasTargets() ? pictures.view.stream() : 0U; }

    // Over the picture in `image`, before and after in eShaderReadOnlyOptimal. The image's last frame must be done.
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::Image image,
      vk::ImageView imageView,
      uint64_t samples);

    void cleanUp();

    ~DenoiseStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    Pictures pictures{};
    VulkanBuffer unused;
    // One buffer and one set for each pass of each swapchain image.
    std::vector<VulkanBuffer> uniforms{};
    DescriptorSetGroup descriptors;

    vk::PipelineLayout joinLayout{};
    vk::Pipeline joinPipeline{};
    vk::PipelineLayout filterLayout{};
    vk::Pipeline filterPipeline{};
    vk::PipelineLayout showLayout{};
    vk::Pipeline showPipeline{};

    void createSets(uint32_t swapchainImages);
    void createPipelines();
    void destroyPipelines();
    void writeSet(uint32_t set, uint32_t pass, vk::ImageView imageView);
};

}// namespace Kataglyphis::VulkanRendererInternals
