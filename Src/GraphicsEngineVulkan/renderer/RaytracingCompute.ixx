module;

#include "renderer/pushConstants/PushConstantRayTracing.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.raytracing_compute;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;

export namespace Kataglyphis::VulkanRendererInternals {

// Raytracing's picture from ray_traced_bvh.slang's compute pass, for a device without a ray-tracing pipeline.
class RaytracingCompute
{
  public:
    RaytracingCompute();

    RaytracingCompute(const RaytracingCompute &) = delete;
    RaytracingCompute &operator=(const RaytracingCompute &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device,
      std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);

    void shaderHotReload(std::span<const vk::DescriptorSetLayout> descriptor_set_layouts);

    // Leaves renderImage as Raytracing does; `raysPerPixel`, at most, splits it into planPathTracingDispatches' tiles.
    void recordCommands(vk::CommandBuffer &commandBuffer,
      VulkanImage &renderImage,
      vk::Extent2D extent,
      std::span<const vk::DescriptorSet> descriptorSets,
      uint32_t raysPerPixel,
      const RayTracedSky &sky);

    void cleanUp();

    ~RaytracingCompute();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline pipeline{};

    void createPipeline(std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);
};

}// namespace Kataglyphis::VulkanRendererInternals
