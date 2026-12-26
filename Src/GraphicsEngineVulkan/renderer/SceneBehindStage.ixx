module;

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"

export module kataglyphis.vulkan.scene_behind_stage;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's scene_behind.slang: the lit picture and its depth that glass is drawn over, level by level half as large.
class SceneBehindStage
{
  public:
    // The light, and in the alpha the depth it stands at.
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;

    SceneBehindStage();

    SceneBehindStage(const SceneBehindStage &) = delete;
    SceneBehindStage &operator=(const SceneBehindStage &) = delete;

    // The pool records the one-off clear of the texel that stands in for the picture.
    void init(const std::shared_ptr<VulkanDevice> &in_device, vk::CommandPool commandPool, uint32_t in_imageCount);
    // At a new scene extent or image count; released targets stay released.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D sceneExtent, uint32_t in_imageCount);
    void shaderHotReload();

    // The picture's levels and the depth that glass draws into, which exist only while a frame shows glass.
    struct Targets
    {
        vk::Extent2D extent;
        std::unique_ptr<Kataglyphis::Texture> picture;
        // Each level alone, to draw into and to halve; gone before the picture.
        std::vector<vk::UniqueImageView> levels;
        std::unique_ptr<Kataglyphis::Texture> depth;
    };
    [[nodiscard]] bool hasTargets() const { return targets.picture != nullptr; }
    void createTargets(vk::Extent2D sceneExtent);
    // Handed out, so the frames in flight that still read them can finish first.
    [[nodiscard]] Targets takeTargets() { return std::exchange(targets, Targets{}); }

    // Before the frame's first draw, whose set names the picture although only the glass reads it.
    void beginFrame(vk::CommandBuffer commandBuffer, uint32_t imageIndex);
    // Outside rendering: takes the picture of `colour`, an attachment before and after, and of `depth`, one sample a
    // pixel in eShaderReadOnlyOptimal. Leaves a copy of that depth as an attachment for the glass.
    void recordCommands(vk::CommandBuffer commandBuffer, Kataglyphis::Texture &colour, Kataglyphis::Texture &depth);

    // The depth of what stands before the glass, for the glass to test and write; no later pass sees it.
    [[nodiscard]] vk::ImageView glassDepthView() const { return targets.depth->getImageView(); }

    // What the lit passes bind, in eShaderReadOnlyOptimal: every level, or without targets one black texel.
    [[nodiscard]] Kataglyphis::Texture &boundPicture() const { return targets.picture ? *targets.picture : *nothing; }
    [[nodiscard]] vk::Sampler getSampler() const { return sampler; }
    // The picture and the depth, for the scene-target footprint.
    [[nodiscard]] std::array<Kataglyphis::Texture *, 2> targetTextures() const
    { return { targets.picture.get(), targets.depth.get() }; }

    void cleanUp();

    ~SceneBehindStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    uint32_t imageCount{ 0 };
    uint32_t frameImage{ 0 };
    Targets targets;
    std::unique_ptr<Kataglyphis::Texture> nothing;
    vk::Sampler sampler{};
    // A set for each level of each swapchain image: a frame writes its own, which nothing in flight binds.
    DescriptorSetGroup descriptors;

    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline copyPipeline{};
    vk::Pipeline halfPipeline{};

    void createSets(uint32_t in_imageCount);
    void createPipelines();
    void destroyPipelines();
    void recordDepthCopy(vk::CommandBuffer commandBuffer, vk::Image depth) const;
    void recordLevel(vk::CommandBuffer commandBuffer, uint32_t level) const;
    [[nodiscard]] bool ready() const;
};

}// namespace Kataglyphis::VulkanRendererInternals
