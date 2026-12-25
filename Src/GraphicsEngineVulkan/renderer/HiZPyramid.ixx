module;

#include <cstdint>
#include <memory>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"

export module kataglyphis.vulkan.hi_z_pyramid;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;

export namespace Kataglyphis::VulkanRendererInternals {

// The farthest depths of a depth buffer, halved down to one texel: OxidANT's box_cull.slang asks it what hides a box.
class HiZPyramid
{
  public:
    HiZPyramid();

    HiZPyramid(const HiZPyramid &) = delete;
    HiZPyramid &operator=(const HiZPyramid &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t swapchainImages);
    // A picture of the new extent where there is one, and sets for a new image count, which needs an idle device.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D depthExtent, uint32_t swapchainImages);
    void shaderHotReload();

    // The depth buffer's extent it was made for, empty without one.
    [[nodiscard]] vk::Extent2D depthExtent() const { return picture ? picture->depthExtent : vk::Extent2D{}; }
    void createPicture(vk::Extent2D depthExtent);
    // Handed out, so the frames in flight that still use it can finish first.
    [[nodiscard]] std::shared_ptr<void> takePicture() { return std::shared_ptr<void>(std::move(picture)); }

    // All levels for a shader to load from, in eGeneral.
    [[nodiscard]] vk::ImageView view() const { return picture ? *picture->whole : vk::ImageView{}; }
    [[nodiscard]] vk::Image image() const { return picture ? picture->image.getImage() : vk::Image{}; }
    [[nodiscard]] const std::vector<vk::Extent2D> &levelExtents() const;
    [[nodiscard]] vk::DeviceSize pictureBytes() const;

    // `depth` is sampleable in eShaderReadOnlyOptimal. A frame builds once from each kind, the image's last being done.
    void recordBuild(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::ImageView depth,
      vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1);

    void cleanUp();

    ~HiZPyramid();

  private:
    // The views stand behind the image, so they go first.
    struct Picture
    {
        vk::Extent2D depthExtent{};
        std::vector<vk::Extent2D> extents;
        VulkanImage image;
        vk::UniqueImageView whole;
        // One storage view a level, finest first.
        std::vector<vk::UniqueImageView> levels;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    std::unique_ptr<Picture> picture;
    // For each swapchain image and kind of depth, one sample a pixel or several: a set a level, written as it records.
    DescriptorSetGroup descriptors;
    uint32_t imageCount{ 0 };

    vk::PipelineLayout layout{};
    vk::Pipeline pipeline{};
    // The finest level over a multisampled depth buffer.
    vk::PipelineLayout samplesLayout{};
    vk::Pipeline samplesPipeline{};

    void createSets();
    void createPipelines();
    void destroyPipelines();
};

}// namespace Kataglyphis::VulkanRendererInternals
