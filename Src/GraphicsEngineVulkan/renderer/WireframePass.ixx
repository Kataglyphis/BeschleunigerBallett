module;

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.wireframe_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.scene;

export namespace Kataglyphis::VulkanRendererInternals {

// The wireframe view's edges over the faces either raster path drew, from line lists made the first time it is chosen.
class WireframePass
{
  public:
    WireframePass();

    WireframePass(const WireframePass &) = delete;
    WireframePass &operator=(const WireframePass &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device,
      std::span<const vk::DescriptorSetLayout> descriptorSetLayouts,
      vk::Format colorFormat,
      vk::Format depthFormat);
    void shaderHotReload(std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);

    // One mesh's lines in the shared index buffer.
    struct EdgeRange
    {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
    };
    // Every mesh's lines, by the flat index the object descriptions have.
    struct Edges
    {
        VulkanBuffer indices;
        std::vector<EdgeRange> ranges;
    };

    [[nodiscard]] bool hasEdges() const { return edges != nullptr; }
    // Reads the scene's index buffers back and waits for them; a failed copy logs why and leaves the scene without lines.
    void createEdges(vk::CommandPool commandPool, Kataglyphis::Scene &scene);
    // Handed out, so the frames in flight that still draw them can finish first.
    [[nodiscard]] std::shared_ptr<Edges> takeEdges();

    // Inside a pass of init()'s formats at `samples` with the scene's depth attached, which the lines test and never write.
    void recordCommands(vk::CommandBuffer commandBuffer,
      Kataglyphis::Scene &scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum,
      vk::SampleCountFlagBits samples);

    void cleanUp();

    ~WireframePass();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format color_format{ vk::Format::eUndefined };
    vk::Format depth_format{ vk::Format::eUndefined };
    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline pipeline{};
    // Made the first time the lines go into multisampled targets.
    vk::Pipeline multisampledPipeline{};
    std::shared_ptr<Edges> edges;

    void createPipelineLayout(std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);
    [[nodiscard]] vk::Pipeline createPipeline(vk::SampleCountFlagBits samples) const;
    void destroyPipelines();
};

}// namespace Kataglyphis::VulkanRendererInternals
