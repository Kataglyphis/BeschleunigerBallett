module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.pose_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.scene;

export namespace Kataglyphis::VulkanRendererInternals {

// pose_vertices.slang over every mesh a clip moves, into the vertex buffers that every pass draws and traces.
class PosePass
{
  public:
    PosePass();

    PosePass(const PosePass &) = delete;
    PosePass &operator=(const PosePass &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t imageCount);
    // A new swapchain image count: each image has the pose of its own frame.
    void recreateFrameResources(uint32_t imageCount);
    void shaderHotReload();

    // Call only after the image's fence was waited: this writes every model's last pose into that image's buffers.
    void recordPose(vk::CommandBuffer commandBuffer, uint32_t imageIndex, const Kataglyphis::Scene &scene);

    void cleanUp();

    ~PosePass();

  private:
    // One image's pose, mapped, and read by address; it only grows.
    struct PoseBuffer
    {
        VulkanBuffer buffer;
        std::size_t capacity = 0;
        vk::DeviceAddress address = 0;
    };
    struct FramePose
    {
        PoseBuffer matrices;
        PoseBuffer weights;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    std::vector<FramePose> frames;
    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline pipeline{};

    void createPipeline();
    // Makes room for `count` elements of `stride` bytes; false when the memory is not mapped.
    [[nodiscard]] bool
      reserve(PoseBuffer &target, const debug::ObjectName &name, std::size_t count, std::size_t stride);
};

}// namespace Kataglyphis::VulkanRendererInternals
