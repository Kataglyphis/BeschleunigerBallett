module;

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"
#include "renderer/ReflectionLevels.hpp"

export module kataglyphis.vulkan.reflection_stage;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// What smooth surfaces mirror of the deferred path's lit picture: OxidANT's pyramids, then deferred.slang's march.
class ReflectionStage
{
  public:
    static constexpr vk::Format kNearestFormat = vk::Format::eR32Sfloat;
    static constexpr vk::Format kLitFormat = vk::Format::eR16G16B16A16Sfloat;

    ReflectionStage();

    ReflectionStage(const ReflectionStage &) = delete;
    ReflectionStage &operator=(const ReflectionStage &) = delete;

    // `lightingLayouts` are deferred lighting's, after which the pyramids' own set comes.
    void init(const std::shared_ptr<VulkanDevice> &in_device,
      std::span<const vk::DescriptorSetLayout> lightingLayouts,
      uint32_t swapchainImages);
    // Pyramids of the new extent where there are any, and sets for a new image count, which needs an idle device.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D sceneExtent, uint32_t swapchainImages);
    void shaderHotReload(std::span<const vk::DescriptorSetLayout> lightingLayouts);

    // Whether the device shows one stage the lighting's textures and the pyramids at once; a Raspberry Pi 5 does not.
    [[nodiscard]] bool supported() const { return deviceFits; }
    [[nodiscard]] bool hasTargets() const { return pictures != nullptr; }
    void createTargets(vk::Extent2D sceneExtent);
    [[nodiscard]] std::shared_ptr<void> takePictures();
    [[nodiscard]] vk::DeviceSize targetBytes() const;

    // `lit` is the lighting pass's result as a colour attachment, and is one again after; `depth` is sampleable.
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      std::span<const vk::DescriptorSet> lightingSets,
      vk::ImageView depth,
      Kataglyphis::Texture &lit);

    void cleanUp();

    ~ReflectionStage();

  private:
    // A pyramid's image, all its levels for the march and one view a level for the passes that fill it.
    struct Pyramid
    {
        PyramidShape shape{};
        VulkanImage image;
        vk::UniqueImageView whole;
        std::vector<vk::UniqueImageView> levels;
    };

    // Handed out as one, for the frames in flight.
    struct Pictures
    {
        Pyramid nearestDepths;
        Pyramid litPicture;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    bool deviceFits{ false };
    std::unique_ptr<Pictures> pictures;
    uint32_t imageCount{ 0 };
    // reflection_levels.slang's set 0, one for every level of each swapchain image.
    DescriptorSetGroup levelSets;
    // The march's own set, one per swapchain image.
    DescriptorSetGroup marchSets;
    vk::UniqueSampler sampler;

    vk::PipelineLayout levelLayout{};
    vk::Pipeline nearestFirst{};
    vk::Pipeline nearest{};
    vk::Pipeline litFirst{};
    vk::Pipeline litNext{};
    vk::PipelineLayout marchLayout{};
    vk::Pipeline march{};

    void createSets();
    void createPipelines(std::span<const vk::DescriptorSetLayout> lightingLayouts);
    void destroyPipelines();
    [[nodiscard]] Pyramid createPyramid(const PyramidShape &shape, vk::Format format, const char *name) const;
    void writeSets(uint32_t imageIndex, vk::ImageView depth, vk::ImageView lit);
    // Fills `pyramid` level by level and leaves all of it for the fragments to sample.
    void recordPyramid(vk::CommandBuffer commandBuffer,
      Pyramid &pyramid,
      std::array<vk::Pipeline, 2> firstThenRest,
      uint32_t firstSet);
    [[nodiscard]] bool ready(uint32_t imageIndex) const;
};

}// namespace Kataglyphis::VulkanRendererInternals
