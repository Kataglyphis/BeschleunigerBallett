module;

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include <glm/glm.hpp>

#include "renderer/DenoiseView.hpp"
#include "renderer/FrameRetireQueue.hpp"

export module kataglyphis.vulkan.traced_occlusion_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;

export namespace Kataglyphis::VulkanRendererInternals {

// Rays from the G-buffer's surfaces to the sun and into the sky, steadied by OxidANT's occlusion_passes.slang.
class TracedOcclusionStage
{
  public:
    // What the rays look for, beside the camera; a change of it leaves the samples before it out of date.
    struct Query
    {
        // Towards the sun, and the tangent of its angular radius, below 0 without traced shadows.
        glm::vec4 sun{ 0.0F, 1.0F, 0.0F, -1.0F };
        // How far an occluder still hides the sky, 0 without traced occlusion.
        float skyReach{ 0.0F };
        // The renderer's count of what changed the scene in place.
        std::uint64_t sceneChanges{ 0 };

        friend auto operator==(const Query &, const Query &) -> bool = default;
        [[nodiscard]] bool tracesSun() const { return sun.w >= 0.0F; }
        [[nodiscard]] bool tracesSky() const { return skyReach > 0.0F; }
    };

    struct Frame
    {
        Query query{};
        // Without temporal anti-aliasing's jitter, or a still view would find itself beside its last one.
        glm::mat4 viewProjection{ 1.0F };
        // The depth of a point infinitely far away.
        float farthestDepth{ 0.0F };
        std::uint32_t rays{ 1 };
    };

    // What the passes keep from frame to frame, for one extent; empty while a frame traces none of it.
    struct Pictures
    {
        vk::Extent2D extent{};
        // What the frame's rays found, and the normal its depth shows.
        VulkanBuffer found;
        // What the last frame knew and what this one does, in turns.
        std::array<VulkanBuffer, 2> views;
        // The filter's two; the lighting reads the first.
        std::array<VulkanBuffer, 2> shares;
        DenoiseView view;
        Query query{};
        std::uint32_t lastRays{ 0 };
        std::uint32_t framesSinceChange{ 0 };
    };

    TracedOcclusionStage();

    TracedOcclusionStage(const TracedOcclusionStage &) = delete;
    TracedOcclusionStage &operator=(const TracedOcclusionStage &) = delete;

    // `sceneLayout` is set 0's, which the rays read their materials by. A device without ray query gets the unused bytes.
    void init(const std::shared_ptr<VulkanDevice> &in_device,
      vk::DescriptorSetLayout sceneLayout,
      uint32_t swapchainImages);
    // Sets and uniforms per swapchain image, and pictures of the new extent where there are any; the old go to `retire`.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D extent, uint32_t swapchainImages);
    void shaderHotReload(vk::DescriptorSetLayout sceneLayout);

    // Whether the device traces rays and binds a picture's buffers whole; without either the maps and SSAO stay.
    [[nodiscard]] bool fits(vk::Extent2D extent) const;
    [[nodiscard]] bool hasTargets() const { return pictures.extent.width > 0; }
    void createTargets(vk::Extent2D extent);
    // Handed out, so the frames in flight that still use them can finish first, or a screenshot can draw meanwhile.
    [[nodiscard]] Pictures takePictures();
    void givePictures(Pictures &&taken) { pictures = std::move(taken); }
    [[nodiscard]] vk::DeviceSize targetBytes() const;
    // What deferred.slang's lighting binds; a few unused bytes while nothing is traced.
    [[nodiscard]] vk::Buffer sharesBuffer() const
    { return hasTargets() ? pictures.shares[0].getBuffer() : unused.getBuffer(); }

    // `depth` is the G-buffer's in eShaderReadOnlyOptimal, `sceneSet` set 0. The image's last frame must be done.
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::DescriptorSet sceneSet,
      vk::ImageView depth,
      const vk::AccelerationStructureKHR &tlas,
      const Frame &frame);

    void cleanUp();

    ~TracedOcclusionStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    Pictures pictures{};
    VulkanBuffer unused;
    // One buffer and one set for each step of each swapchain image.
    std::vector<VulkanBuffer> uniforms{};
    DescriptorSetGroup descriptors;

    vk::PipelineLayout raysLayout{};
    vk::Pipeline raysPipeline{};
    vk::PipelineLayout joinLayout{};
    vk::Pipeline joinPipeline{};
    vk::PipelineLayout filterLayout{};
    vk::Pipeline filterPipeline{};

    void createSets(uint32_t swapchainImages);
    void createPipelines(vk::DescriptorSetLayout sceneLayout);
    void destroyPipelines();
    // This frame's view after the last one's, whose samples go on on the same surfaces.
    void startFrame(const Frame &frame);
    void writeSet(uint32_t set, uint32_t step, vk::ImageView depth, const vk::AccelerationStructureKHR &tlas);
};

}// namespace Kataglyphis::VulkanRendererInternals
