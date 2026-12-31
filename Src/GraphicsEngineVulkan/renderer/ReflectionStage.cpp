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
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "common/host_device_shared_vars.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/MaterialPassBindings.hpp"
#include "renderer/ReflectionLevels.hpp"
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.reflection_stage;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.sampler_builder;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.texture;

namespace {
// reflection_levels.slang's set 0, as the WebGPU layout has it.
constexpr uint32_t kDepthBinding = 0;
constexpr uint32_t kDepthBelowBinding = 1;
constexpr uint32_t kLitBelowBinding = 2;
constexpr uint32_t kSamplerBinding = 3;

// Down from a side of 65536, past every device's maxImageDimension2D.
constexpr uint32_t kMaxNearestLevels = 16;
constexpr uint32_t kSetsPerImage = kMaxNearestLevels + Kataglyphis::VulkanRendererInternals::kMaxLitLevels;

constexpr vk::PipelineStageFlags2 kFragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::PipelineStageFlags2 kColorOutput = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::AccessFlags2 kColorWrite = vk::AccessFlagBits2::eColorAttachmentWrite;
constexpr vk::AccessFlags2 kColorReadWrite = vk::AccessFlagBits2::eColorAttachmentRead | kColorWrite;
constexpr vk::AccessFlags2 kSampledRead = vk::AccessFlagBits2::eShaderSampledRead;

vk::UniqueImageView levelsView(vk::Device device,
  vk::Image image,
  vk::Format format,
  uint32_t first,
  uint32_t count,
  const Kataglyphis::debug::ObjectName &name)
{
    const vk::ImageViewCreateInfo info{ {},
        image,
        vk::ImageViewType::e2D,
        format,
        vk::ComponentMapping{},
        vk::ImageSubresourceRange{ vk::ImageAspectFlagBits::eColor, first, count, 0, 1 } };
    vk::UniqueImageView view =
      Kataglyphis::vkCheck(device.createImageViewUnique(info), "Failed to create a reflection pyramid's view!");
    Kataglyphis::debug::nameObject(device, *view, name);
    return view;
}
}// namespace

Kataglyphis::VulkanRendererInternals::ReflectionStage::ReflectionStage() = default;

void Kataglyphis::VulkanRendererInternals::ReflectionStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  std::span<const vk::DescriptorSetLayout> lightingLayouts,
  uint32_t swapchainImages)
{
    device = in_device;
    imageCount = swapchainImages;
    const bool indexed_textures = device->materialTextureIndexing() != MaterialTextureIndexing::DrawSet;
    deviceFits = fitsStage(reflectionPassTextures(indexed_textures), device->getLimits());
    if (!deviceFits) {
        spdlog::info("Reflections are off for good: this device shows a fragment stage too few textures at once.");
        return;
    }
    // The blur's taps filter, the march filters between two levels, and the picture's edge clamps.
    const vk::SamplerCreateInfo sampler_info = buildSamplerCreateInfo(vk::Filter::eLinear,
      vk::SamplerAddressMode::eClampToEdge,
      static_cast<float>(kMaxLitLevels),
      VK_FALSE,
      1.0F,
      vk::BorderColor::eFloatOpaqueBlack);
    sampler = vkCheck(
      device->getLogicalDevice().createSamplerUnique(sampler_info), "Failed to create the reflections' sampler!");
    debug::nameObject(device->getLogicalDevice(), *sampler, "reflection levels");
    createSets();
    createPipelines(lightingLayouts);
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::createSets()
{
    const vk::ShaderStageFlags fragment = vk::ShaderStageFlagBits::eFragment;
    levelSets.addBinding(kDepthBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kDepthBelowBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kLitBelowBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kSamplerBinding, vk::DescriptorType::eSampler, 1, fragment);
    marchSets.addBindings(reflectionBindings());
    if (!levelSets.create(device, "reflection levels", imageCount * kSetsPerImage)
        || !marchSets.create(device, "reflections", imageCount)) {
        spdlog::error("Failed to create the reflections' descriptor resources!");
        return;
    }
    for (uint32_t set = 0; set < imageCount * kSetsPerImage; ++set) {
        levelSets.writeImage(set, kSamplerBinding, nullptr, vk::ImageLayout::eUndefined, *sampler);
    }
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::createPipelines(
  std::span<const vk::DescriptorSetLayout> lightingLayouts)
{
    // Post's SV_VulkanVertexID triangle in front of the fragment entries; the paths resolve from the repo root.
    const std::string spv_dir = "Resources/ShadersSlang/build/spirv/";
    const std::string vertex = spv_dir + "post/post.vs_main.spv";
    const vk::Device logical = device->getLogicalDevice();

    const std::array<vk::DescriptorSetLayout, 1> level_layouts = { levelSets.getLayout() };
    levelLayout = vkCheck(logical.createPipelineLayout(buildPipelineLayoutCreateInfo(level_layouts)),
      "Failed to create the reflection levels' pipeline layout!");
    debug::nameObject(logical, levelLayout, "reflection levels layout");
    std::vector<vk::DescriptorSetLayout> march_layouts(lightingLayouts.begin(), lightingLayouts.end());
    march_layouts.push_back(marchSets.getLayout());
    marchLayout = vkCheck(logical.createPipelineLayout(buildPipelineLayoutCreateInfo(march_layouts)),
      "Failed to create the reflections' pipeline layout!");
    debug::nameObject(logical, marchLayout, "reflections layout");

    const auto build = [&](
                         const std::string &fragment, vk::PipelineLayout layout, vk::Format format, const char *name) {
        ShaderStagePair stages{ device, vertex, spv_dir + fragment };
        return PipelineBuilder()
          .setShaderStages({ stages.stages().begin(), stages.stages().end() })
          .setVertexInput({}, {})
          .setCullMode(vk::CullModeFlagBits::eNone)
          .setDepthTest(false)
          .setDepthWrite(false)
          .setRenderingFormats({ format })
          .setDebugName(name)
          .build(logical, layout, device->getPipelineCache(), "Failed to create a reflection pipeline!");
    };
    const std::string levels = "reflection_levels/reflection_levels.";
    nearestFirst = build(levels + "fs_nearest_first.spv", levelLayout, kNearestFormat, "nearest depths, first");
    nearest = build(levels + "fs_nearest.spv", levelLayout, kNearestFormat, "nearest depths");
    litFirst = build(levels + "fs_lit_first.spv", levelLayout, kLitFormat, "lit levels, first");
    litNext = build(levels + "fs_lit.spv", levelLayout, kLitFormat, "lit levels");
    march = build("deferred/deferred.reflections_fs_main.spv", marchLayout, kLitFormat, "reflections");
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::destroyPipelines()
{
    // The levels' four share one layout, which goes with the last.
    vk::PipelineLayout shared_elsewhere{};
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, nearestFirst, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(logical, nearest, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(logical, litFirst, shared_elsewhere);
    Kataglyphis::destroyPipelineAndLayout(logical, litNext, levelLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, march, marchLayout);
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::shaderHotReload(
  std::span<const vk::DescriptorSetLayout> lightingLayouts)
{
    if (!deviceFits) { return; }
    destroyPipelines();
    createPipelines(lightingLayouts);
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D sceneExtent,
  uint32_t swapchainImages)
{
    if (!deviceFits) { return; }
    if (swapchainImages != imageCount) {
        imageCount = swapchainImages;
        levelSets.cleanUp();
        marchSets.cleanUp();
        createSets();
    }
    if (!hasTargets()) { return; }
    retireInto(retire, takePictures());
    createTargets(sceneExtent);
}

auto Kataglyphis::VulkanRendererInternals::ReflectionStage::createPyramid(const PyramidShape &shape,
  vk::Format format,
  const char *name) const -> Pyramid
{
    Pyramid made;
    made.shape = shape;
    made.image.create(device,
      name,
      shape.extent.width,
      shape.extent.height,
      shape.levels,
      format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    const vk::Device logical = device->getLogicalDevice();
    made.whole = levelsView(logical, made.image.getImage(), format, 0, shape.levels, name);
    for (uint32_t level = 0; level < shape.levels; ++level) {
        made.levels.push_back(
          levelsView(logical, made.image.getImage(), format, level, 1, debug::ObjectName(name, level)));
    }
    return made;
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::createTargets(vk::Extent2D sceneExtent)
{
    auto made = std::make_unique<Pictures>();
    made->nearestDepths = createPyramid(nearestDepthsShape(sceneExtent), kNearestFormat, "nearest depths");
    made->litPicture = createPyramid(litLevelsShape(sceneExtent), kLitFormat, "lit levels");
    pictures = std::move(made);
}

std::shared_ptr<void> Kataglyphis::VulkanRendererInternals::ReflectionStage::takePictures()
{ return std::shared_ptr<void>(std::move(pictures)); }

vk::DeviceSize Kataglyphis::VulkanRendererInternals::ReflectionStage::targetBytes() const
{
    if (!pictures) { return 0; }
    const auto texels = [](const PyramidShape &shape) {
        vk::DeviceSize sum = 0;
        for (uint32_t level = 0; level < shape.levels; ++level) {
            const vk::Extent2D size = levelExtent(shape.extent, level);
            sum += vk::DeviceSize{ size.width } * size.height;
        }
        return sum;
    };
    return texels(pictures->nearestDepths.shape) * 4U + texels(pictures->litPicture.shape) * 8U;
}

bool Kataglyphis::VulkanRendererInternals::ReflectionStage::ready(uint32_t imageIndex) const
{
    return pictures && imageIndex < imageCount && marchSets.sets().size() >= imageCount
           && levelSets.sets().size() >= std::size_t{ imageCount } * kSetsPerImage
           && pictures->nearestDepths.levels.size() <= kMaxNearestLevels && static_cast<bool>(march);
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::writeSets(uint32_t imageIndex,
  vk::ImageView depth,
  vk::ImageView lit)
{
    // Each step's entry reads only what is written here; the other bindings of its set stay empty.
    const auto sampled = vk::ImageLayout::eShaderReadOnlyOptimal;
    const uint32_t first_nearest = imageIndex * kSetsPerImage;
    const auto &nearest_levels = pictures->nearestDepths.levels;
    levelSets.writeImage(first_nearest, kDepthBinding, depth, sampled);
    for (uint32_t level = 1; level < nearest_levels.size(); ++level) {
        levelSets.writeImage(first_nearest + level, kDepthBelowBinding, *nearest_levels[level - 1], sampled);
    }
    const uint32_t first_lit = first_nearest + kMaxNearestLevels;
    const auto &lit_levels = pictures->litPicture.levels;
    levelSets.writeImage(first_lit, kDepthBinding, depth, sampled);
    levelSets.writeImage(first_lit, kLitBelowBinding, lit, sampled);
    for (uint32_t level = 1; level < lit_levels.size(); ++level) {
        levelSets.writeImage(first_lit + level, kLitBelowBinding, *lit_levels[level - 1], sampled);
    }
    marchSets.writeImage(imageIndex, NEAREST_DEPTHS_BINDING, *pictures->nearestDepths.whole, sampled);
    marchSets.writeImage(imageIndex, LIT_LEVELS_BINDING, *pictures->litPicture.whole, sampled, *sampler);
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::recordPyramid(vk::CommandBuffer commandBuffer,
  Pyramid &pyramid,
  std::array<vk::Pipeline, 2> firstThenRest,
  uint32_t firstSet)
{
    const vk::Image image = pyramid.image.getImage();
    // UNDEFINED: every texel is written. The frames in flight share it, so the last one's march is waited out.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eColorAttachmentOptimal,
        kColorOutput | kFragment,
        kColorWrite,
        kColorOutput,
        kColorWrite,
        vk::ImageAspectFlagBits::eColor,
        0,
        pyramid.shape.levels));
    for (uint32_t level = 0; level < pyramid.shape.levels; ++level) {
        const vk::Extent2D extent = levelExtent(pyramid.shape.extent, level);
        const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(
          *pyramid.levels[level], vk::ImageLayout::eColorAttachmentOptimal, vk::AttachmentLoadOp::eDontCare);
        commandBuffer.beginRendering(
          buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
        setFullExtentViewportAndScissor(commandBuffer, extent);
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, firstThenRest[level == 0 ? 0 : 1]);
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eGraphics, levelLayout, 0, 1, &levelSets.sets()[firstSet + level], 0, nullptr);
        commandBuffer.draw(3, 1, 0, 0);
        commandBuffer.endRendering();
        // The next level reads this one, and the march all of them.
        recordImageBarrier(commandBuffer,
          buildImageMemoryBarrier(image,
            vk::ImageLayout::eColorAttachmentOptimal,
            vk::ImageLayout::eShaderReadOnlyOptimal,
            kColorOutput,
            kColorWrite,
            kFragment,
            kSampledRead,
            vk::ImageAspectFlagBits::eColor,
            level,
            1));
    }
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  std::span<const vk::DescriptorSet> lightingSets,
  vk::ImageView depth,
  Kataglyphis::Texture &lit)
{
    if (!ready(imageIndex)) {
        spdlog::error("ReflectionStage::recordCommands: no set, pyramid or pipeline for image {}", imageIndex);
        return;
    }
    // The image's last frame is done, so nothing reads its sets.
    writeSets(imageIndex, depth, lit.getImageView());

    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(lit.getImage(),
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        kColorOutput,
        kColorWrite,
        kFragment,
        kSampledRead));
    const uint32_t first_set = imageIndex * kSetsPerImage;
    recordPyramid(commandBuffer, pictures->nearestDepths, { nearestFirst, nearest }, first_set);
    recordPyramid(commandBuffer, pictures->litPicture, { litFirst, litNext }, first_set + kMaxNearestLevels);
    // The first level holds a copy of the picture, so the march writes over what it reads there.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(lit.getImage(),
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal,
        kFragment,
        vk::AccessFlagBits2::eNone,
        kColorOutput,
        kColorReadWrite));

    const vk::Extent2D extent = pictures->litPicture.shape.extent;
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(
      lit.getImageView(), vk::ImageLayout::eColorAttachmentOptimal, vk::AttachmentLoadOp::eLoad);
    commandBuffer.beginRendering(
      buildRenderingInfo(extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, march);
    std::vector<vk::DescriptorSet> sets(lightingSets.begin(), lightingSets.end());
    sets.push_back(marchSets.sets()[imageIndex]);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, marchLayout, 0, static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);
    commandBuffer.draw(3, 1, 0, 0);
    commandBuffer.endRendering();
}

void Kataglyphis::VulkanRendererInternals::ReflectionStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    destroyPipelines();
    levelSets.cleanUp();
    marchSets.cleanUp();
    pictures.reset();
    sampler.reset();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::ReflectionStage::~ReflectionStage() { cleanUp(); }
