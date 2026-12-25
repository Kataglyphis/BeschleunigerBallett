module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.compute_bvh;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.scene;

export namespace Kataglyphis::VulkanRendererInternals {

// The top level that bvh_rays.slang walks on a device without ray tracing, rebuilt by OxidANT for every traced frame.
class ComputeBvh
{
  public:
    ComputeBvh();

    ComputeBvh(const ComputeBvh &) = delete;
    ComputeBvh &operator=(const ComputeBvh &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t imageCount);
    // A new swapchain image count: each image has the top level of its own frame.
    void recreateFrameResources(uint32_t imageCount);

    // Whether a ray can hit anything in `scene`; the renderer draws raster until one can.
    [[nodiscard]] static bool holds(const Kataglyphis::Scene &scene);
    // Rebuilds the image's top level where the models stand now; call only once the image's last frame is done.
    [[nodiscard]] bool build(uint32_t imageIndex, const Kataglyphis::Scene &scene);
    // The image's buffers, for TRACE_NODES_BINDING and TRACE_INSTANCES_BINDING, after a build that succeeded.
    [[nodiscard]] vk::Buffer nodes(uint32_t imageIndex) const { return frames[imageIndex].nodes.buffer.getBuffer(); }
    [[nodiscard]] vk::Buffer instances(uint32_t imageIndex) const
    { return frames[imageIndex].instances.buffer.getBuffer(); }

    void cleanUp();

    ~ComputeBvh();

  private:
    // Mapped, and it only grows.
    struct MappedArray
    {
        VulkanBuffer buffer;
        std::size_t capacity = 0;
    };
    struct FrameTopLevel
    {
        MappedArray nodes;
        MappedArray instances;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    std::vector<FrameTopLevel> frames;

    // False when the memory is not mapped.
    [[nodiscard]] bool write(MappedArray &target, const debug::ObjectName &name, std::span<const std::uint8_t> bytes);
};

}// namespace Kataglyphis::VulkanRendererInternals
