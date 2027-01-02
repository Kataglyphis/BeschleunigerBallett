module;

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

#include "renderer/LevelOfDetail.hpp"

export module kataglyphis.vulkan.outline_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// The line round the part an editor picked, as OxidANT draws it: the part's silhouette in a pass of its own, then the
// pixels beside it over the finished picture, right below the editor. The first frame with a part makes all of it.
class OutlinePass
{
  public:
    // The picked part, as the frame draws it.
    struct Part
    {
        Mesh *mesh = nullptr;
        // The flat object-description index.
        uint32_t objectIndex = 0;
        // From the mesh's vertices to the world, and on to clip space without the temporal stage's jitter.
        glm::mat4 place{ 1.0F };
        glm::mat4 viewProjection{ 1.0F };
        std::optional<LodView> lod;
        // The pixels the line may touch, and its width.
        vk::Rect2D pixels{};
        float width = 1.0F;
        glm::vec4 color{ 1.0F };
    };
    // Both of the output's extent: the samples, and what they resolve into.
    struct Pictures
    {
        std::unique_ptr<Texture> samples;
        std::unique_ptr<Texture> resolved;
    };

    OutlinePass();

    OutlinePass(const OutlinePass &) = delete;
    OutlinePass &operator=(const OutlinePass &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device,
      vk::Format lineFormat,
      std::span<const vk::DescriptorSetLayout> materialLayouts,
      uint32_t imageCount);
    void shaderHotReload(std::span<const vk::DescriptorSetLayout> materialLayouts);
    // For a swapchain with another number of images, once their last frames are done.
    void recreateFrameResources(uint32_t imageCount);

    [[nodiscard]] bool hasPictures() const { return pictures.resolved != nullptr; }
    // Handed out, so the frames in flight that still read them can finish first.
    [[nodiscard]] Pictures takePictures();

    // Null while nothing is picked; for the memory report.
    [[nodiscard]] std::array<Texture *, 2> targetTextures() const
    { return { pictures.samples.get(), pictures.resolved.get() }; }

    // Draws the silhouette of `part` for a picture of `extent`; the editor's pass then draws the line of line().
    void recordSilhouette(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      std::span<const vk::DescriptorSet> materialSets,
      const Part &part,
      vk::Extent2D extent);
    // What the editor's pass of this frame draws, none unless the frame recorded a silhouette.
    [[nodiscard]] const OutlineDraw &line() const { return drawn; }
    // Before each frame's stages.
    void beginFrame() { drawn = OutlineDraw{}; }

    void cleanUp();

    ~OutlinePass();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format line_format{ vk::Format::eUndefined };
    std::vector<vk::DescriptorSetLayout> material_layouts;
    Pictures pictures;
    DescriptorSetGroup descriptors;
    std::vector<VulkanBuffer> uniforms;
    vk::PipelineLayout silhouetteLayout{};
    vk::Pipeline silhouettePipeline{};
    vk::PipelineLayout lineLayout{};
    vk::Pipeline linePipeline{};
    OutlineDraw drawn{};

    void createSets(uint32_t imageCount);
    void createPipelines();
    void destroyPipelines();
    void createPictures(vk::Extent2D extent);
};

}// namespace Kataglyphis::VulkanRendererInternals
