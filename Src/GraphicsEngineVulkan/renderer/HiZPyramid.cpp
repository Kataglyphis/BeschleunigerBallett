module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/Utilities.hpp"
#include "oxidant_bridge/occlusion.h"
#include "renderer/CullUniforms.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.hi_z_pyramid;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.shader_helper;

namespace {
// hi_z_build.slang's set 0.
constexpr uint32_t kSourceBinding = 0;
constexpr uint32_t kLevelBinding = 1;
constexpr uint32_t kSourceSamplesBinding = 2;

constexpr vk::Format kFormat = vk::Format::eR32Sfloat;
// Down from a side of 65536, past every device's maxImageDimension2D.
constexpr uint32_t kMaxLevels = 16;
// For a depth of one sample a pixel, and for one of several.
constexpr uint32_t kDepthKinds = 2;

constexpr vk::PipelineStageFlags2 kCompute = vk::PipelineStageFlagBits2::eComputeShader;

vk::UniqueImageView levelView(vk::Device device, vk::Image image, uint32_t first, uint32_t count, const char *name)
{
    const vk::ImageViewCreateInfo info{ {},
        image,
        vk::ImageViewType::e2D,
        kFormat,
        vk::ComponentMapping{},
        vk::ImageSubresourceRange{ vk::ImageAspectFlagBits::eColor, first, count, 0, 1 } };
    vk::UniqueImageView view =
      Kataglyphis::vkCheck(device.createImageViewUnique(info), "Failed to create a depth pyramid's view!");
    Kataglyphis::debug::nameObject(device, *view, name);
    return view;
}
}// namespace

Kataglyphis::VulkanRendererInternals::HiZPyramid::HiZPyramid() = default;

void Kataglyphis::VulkanRendererInternals::HiZPyramid::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t swapchainImages)
{
    device = in_device;
    imageCount = swapchainImages;
    createSets();
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::createSets()
{
    descriptors.addBinding(kSourceBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(kLevelBinding, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(kSourceSamplesBinding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute);
    if (!descriptors.create(device, "depth pyramid", imageCount * kDepthKinds * kMaxLevels)) {
        spdlog::error("Failed to create the depth pyramid's descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::createPipelines()
{
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/culling/";
    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const std::array<vk::PushConstantRange, 1> ranges = { vk::PushConstantRange{
      vk::ShaderStageFlagBits::eCompute, 0, sizeof(PushConstantHiZ) } };
    const ComputePipelineHandles one =
      createComputePipeline(device, slang_spv_dir + "hi_z_build.hi_z_main.spv", layouts, ranges);
    const ComputePipelineHandles several =
      createComputePipeline(device, slang_spv_dir + "hi_z_build.hi_z_samples_main.spv", layouts, ranges);
    layout = one.layout;
    pipeline = one.pipeline;
    samplesLayout = several.layout;
    samplesPipeline = several.pipeline;
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::destroyPipelines()
{
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, pipeline, layout);
    Kataglyphis::destroyPipelineAndLayout(logical, samplesPipeline, samplesLayout);
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::shaderHotReload()
{
    destroyPipelines();
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D depthExtent,
  uint32_t swapchainImages)
{
    if (swapchainImages != imageCount) {
        imageCount = swapchainImages;
        descriptors.cleanUp();
        createSets();
    }
    if (!picture || picture->depthExtent == depthExtent) { return; }
    retireInto(retire, takePicture());
    createPicture(depthExtent);
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::createPicture(vk::Extent2D depthExtent)
{
    picture.reset();
    auto made = std::make_unique<Picture>();
    for (const kataglyphis::oxidant::occlusion::HiZLevel &level :
      kataglyphis::oxidant::occlusion::hi_z_levels(depthExtent.width, depthExtent.height)) {
        made->extents.emplace_back(level.width, level.height);
    }
    if (made->extents.empty() || made->extents.size() > kMaxLevels) {
        spdlog::error("No depth pyramid for {}x{}.", depthExtent.width, depthExtent.height);
        return;
    }
    made->depthExtent = depthExtent;
    const auto levels = static_cast<uint32_t>(made->extents.size());
    made->image.create(device,
      "depth pyramid",
      made->extents.front().width,
      made->extents.front().height,
      levels,
      kFormat,
      vk::ImageTiling::eOptimal,
      // A test copies the levels out.
      vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    const vk::Device logical = device->getLogicalDevice();
    made->whole = levelView(logical, made->image.getImage(), 0, levels, "depth pyramid");
    for (uint32_t level = 0; level < levels; ++level) {
        made->levels.push_back(levelView(logical, made->image.getImage(), level, 1, "depth pyramid level"));
    }
    picture = std::move(made);
}

auto Kataglyphis::VulkanRendererInternals::HiZPyramid::levelExtents() const -> const std::vector<vk::Extent2D> &
{
    static const std::vector<vk::Extent2D> none;
    return picture ? picture->extents : none;
}

vk::DeviceSize Kataglyphis::VulkanRendererInternals::HiZPyramid::pictureBytes() const
{
    vk::DeviceSize texels = 0;
    for (const vk::Extent2D &level : levelExtents()) { texels += vk::DeviceSize{ level.width } * level.height; }
    return texels * sizeof(float);
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::recordBuild(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  vk::ImageView depth,
  vk::SampleCountFlagBits samples)
{
    const bool multisampled = samples != vk::SampleCountFlagBits::e1;
    const uint32_t first_set = (imageIndex * kDepthKinds + (multisampled ? 1U : 0U)) * kMaxLevels;
    if (!picture || std::size_t{ first_set } + picture->levels.size() > descriptors.sets().size()) {
        spdlog::error("HiZPyramid::recordBuild: no picture or set for image {}", imageIndex);
        return;
    }
    const auto levels = static_cast<uint32_t>(picture->levels.size());
    const vk::Image image = picture->image.getImage();
    // UNDEFINED: every texel is written. Passes and frames in flight share it, so the last one's culling is waited out.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eGeneral,
        kCompute,
        vk::AccessFlagBits2::eShaderStorageWrite,
        kCompute,
        vk::AccessFlagBits2::eShaderStorageWrite,
        vk::ImageAspectFlagBits::eColor,
        0,
        levels));
    vk::Extent2D source = picture->depthExtent;
    for (uint32_t level = 0; level < levels; ++level) {
        const uint32_t set = first_set + level;
        const bool finest = level == 0;
        const bool several = finest && multisampled;
        const vk::PipelineLayout level_layout = several ? samplesLayout : layout;
        // The finest level's other binding stays empty, as no pipeline of this kind of depth reads it.
        descriptors.writeImage(set,
          several ? kSourceSamplesBinding : kSourceBinding,
          finest ? depth : *picture->levels[level - 1],
          finest ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eGeneral);
        descriptors.writeImage(set, kLevelBinding, *picture->levels[level], vk::ImageLayout::eGeneral);
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, several ? samplesPipeline : pipeline);
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eCompute, level_layout, 0, 1, &descriptors.sets()[set], 0, nullptr);
        const vk::Extent2D size = picture->extents[level];
        const PushConstantHiZ constants{ { size.width, size.height }, { source.width, source.height } };
        commandBuffer.pushConstants(level_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(constants), &constants);
        commandBuffer.dispatch((size.width + kHiZWorkgroupEdge - 1) / kHiZWorkgroupEdge,
          (size.height + kHiZWorkgroupEdge - 1) / kHiZWorkgroupEdge,
          1);
        // The next level reads this one, and the culling all of them.
        recordImageBarrier(commandBuffer,
          buildImageMemoryBarrier(image,
            vk::ImageLayout::eGeneral,
            vk::ImageLayout::eGeneral,
            kCompute,
            vk::AccessFlagBits2::eShaderStorageWrite,
            kCompute,
            vk::AccessFlagBits2::eShaderSampledRead,
            vk::ImageAspectFlagBits::eColor,
            level,
            1));
        source = size;
    }
}

void Kataglyphis::VulkanRendererInternals::HiZPyramid::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    destroyPipelines();
    descriptors.cleanUp();
    picture.reset();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::HiZPyramid::~HiZPyramid() { cleanUp(); }
