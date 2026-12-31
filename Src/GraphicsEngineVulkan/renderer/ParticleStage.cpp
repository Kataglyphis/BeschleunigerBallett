module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "common/ImageBarrierHelper.hpp"
#include "common/MemoryHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/Particles.hpp"

module kataglyphis.vulkan.particle_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.shader_helper;

namespace {
// Both particle shaders' set 0 begins with these three.
constexpr std::uint32_t kFrameBinding = 0;
constexpr std::uint32_t kSlotsBinding = 1;
constexpr std::uint32_t kOrderBinding = 2;
// simulate.slang's others.
constexpr std::uint32_t kDrawArgsBinding = 3;
constexpr std::uint32_t kSortStepBinding = 4;
// sprites.slang's others.
constexpr std::uint32_t kDepthBinding = 3;
constexpr std::uint32_t kFogBinding = 4;
constexpr std::uint32_t kFogSamplerBinding = 5;

// particle_frame.slang's Particle, a key and its slot, and the threads of cs_simulate.
constexpr vk::DeviceSize kSlotBytes = 8 * sizeof(float);
constexpr vk::DeviceSize kPlaceBytes = 2 * sizeof(std::uint32_t);
constexpr std::uint32_t kSimulateGroup = 64;
// The sprite's four corners, and the instances the simulation counts.
constexpr vk::DrawIndirectCommand kNobodyDrawn{ 4, 0, 0, 0 };

constexpr vk::PipelineStageFlags2 kCompute = vk::PipelineStageFlagBits2::eComputeShader;
constexpr vk::PipelineStageFlags2 kVertex = vk::PipelineStageFlagBits2::eVertexShader;
constexpr vk::PipelineStageFlags2 kIndirect = vk::PipelineStageFlagBits2::eDrawIndirect;
constexpr vk::PipelineStageFlags2 kTransfer = vk::PipelineStageFlagBits2::eAllTransfer;
constexpr vk::AccessFlags2 kStorageRead = vk::AccessFlagBits2::eShaderStorageRead;
constexpr vk::AccessFlags2 kStorageWrite = vk::AccessFlagBits2::eShaderStorageWrite;
// Relative path: the engine runs from the repo root.
constexpr const char *kShaders = "Resources/ShadersSlang/build/spirv/particles/";
}// namespace

Kataglyphis::VulkanRendererInternals::ParticleStage::ParticleStage() = default;

void Kataglyphis::VulkanRendererInternals::ParticleStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::Format pictureFormat,
  std::uint32_t swapchainImages)
{
    device = in_device;
    picture_format = pictureFormat;
    imageCount = swapchainImages;
    createSets();
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::createSets()
{
    simulateSets.cleanUp();
    spriteSets.cleanUp();
    const vk::ShaderStageFlags compute = vk::ShaderStageFlagBits::eCompute;
    const vk::ShaderStageFlags vertex = vk::ShaderStageFlagBits::eVertex;
    const vk::ShaderStageFlags fragment = vk::ShaderStageFlagBits::eFragment;
    simulateSets.addBinding(kFrameBinding, vk::DescriptorType::eUniformBuffer, 1, compute)
      .addBinding(kSlotsBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kOrderBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kDrawArgsBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kSortStepBinding, vk::DescriptorType::eUniformBufferDynamic, 1, compute);
    spriteSets.addBinding(kFrameBinding, vk::DescriptorType::eUniformBuffer, 1, vertex | fragment)
      .addBinding(kSlotsBinding, vk::DescriptorType::eStorageBuffer, 1, vertex)
      .addBinding(kOrderBinding, vk::DescriptorType::eStorageBuffer, 1, vertex)
      .addBinding(kDepthBinding, vk::DescriptorType::eSampledImage, 1, fragment)
      .addBinding(kFogBinding, vk::DescriptorType::eSampledImage, 1, vertex)
      .addBinding(kFogSamplerBinding, vk::DescriptorType::eSampler, 1, vertex);
    if (!simulateSets.create(device, "particle simulation", imageCount)
        || !spriteSets.create(device, "particle sprites", imageCount)) {
        spdlog::error("Failed to create the particles' descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::recreateFrameResources(std::uint32_t swapchainImages)
{
    if (swapchainImages == imageCount) { return; }
    imageCount = swapchainImages;
    frames.clear();
    createSets();
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::shaderHotReload() { destroyPipelines(); }

void Kataglyphis::VulkanRendererInternals::ParticleStage::createPipelines()
{
    const std::array<vk::DescriptorSetLayout, 1> compute_layouts = { simulateSets.getLayout() };
    const auto kernel = [&](const char *entry, vk::PipelineLayout &layout, vk::Pipeline &pipeline) {
        const ComputePipelineHandles handles =
          createComputePipeline(device, std::string(kShaders) + "simulate." + entry + ".spv", compute_layouts);
        layout = handles.layout;
        pipeline = handles.pipeline;
    };
    kernel("cs_simulate", simulateLayout, simulate);
    kernel("cs_sort", sortLayout, sort);
    kernel("cs_sort_local", sortLocalLayout, sortLocal);

    const vk::Device logical = device->getLogicalDevice();
    const std::array<vk::DescriptorSetLayout, 1> sprite_layouts = { spriteSets.getLayout() };
    spriteLayout = vkCheck(logical.createPipelineLayout(buildPipelineLayoutCreateInfo(sprite_layouts)),
      "Failed to create the particle sprites' pipeline layout!");
    debug::nameObject(logical, spriteLayout, "particle sprites layout");
    ShaderStagePair stages{
        device, std::string(kShaders) + "sprites.vs_vulkan_main.spv", std::string(kShaders) + "sprites.fs_main.spv"
    };
    // The shader compares the depth itself, for the soft edges.
    sprites =
      PipelineBuilder()
        .setShaderStages({ stages.stages().begin(), stages.stages().end() })
        .setVertexInput({}, {})
        .setTopology(vk::PrimitiveTopology::eTriangleStrip)
        .setCullMode(vk::CullModeFlagBits::eNone)
        .setDepthTest(false)
        .setDepthWrite(false)
        .setPremultipliedOver(true)
        .setRenderingFormats({ picture_format })
        .setDebugName("particle sprites")
        .build(logical, spriteLayout, device->getPipelineCache(), "Failed to create the particle sprites' pipeline!");
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::destroyPipelines()
{
    const vk::Device logical = device->getLogicalDevice();
    destroyPipelineAndLayout(logical, simulate, simulateLayout);
    destroyPipelineAndLayout(logical, sort, sortLayout);
    destroyPipelineAndLayout(logical, sortLocal, sortLocalLayout);
    destroyPipelineAndLayout(logical, sprites, spriteLayout);
}

auto Kataglyphis::VulkanRendererInternals::ParticleStage::createPool() const -> std::unique_ptr<Pool>
{
    auto made = std::make_unique<Pool>();
    const auto create = [&](VulkanBuffer &buffer,
                          const char *name,
                          vk::DeviceSize bytes,
                          vk::BufferUsageFlags usage,
                          vk::MemoryPropertyFlags memory) {
        buffer.create(device, name, bytes, usage, memory);
        made->bytes += bytes;
    };
    const vk::MemoryPropertyFlags on_device = vk::MemoryPropertyFlagBits::eDeviceLocal;
    const vk::BufferUsageFlags storage = vk::BufferUsageFlagBits::eStorageBuffer;
    const vk::BufferUsageFlags filled = storage | vk::BufferUsageFlagBits::eTransferDst;
    made->slotCount = step.slots;
    made->places = step.places;
    create(made->slots, "particle slots", step.slots * kSlotBytes, filled, on_device);
    create(made->order, "particle order", step.places * kPlaceBytes, storage, on_device);
    create(made->drawArgs,
      "particle draw",
      sizeof(kNobodyDrawn),
      filled | vk::BufferUsageFlagBits::eIndirectBuffer,
      on_device);

    made->sort = particleSort(step.places);
    made->sortStride = align_up(static_cast<std::uint32_t>(sizeof(ParticleSortUniforms)),
      static_cast<std::uint32_t>(device->getLimits().minUniformBufferOffsetAlignment));
    create(made->sortUniforms,
      "particle sort steps",
      made->sortStride * made->sort.size(),
      vk::BufferUsageFlagBits::eUniformBuffer,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    auto *const mapped = static_cast<std::byte *>(made->sortUniforms.getMappedData());
    for (std::size_t i = 0; i < made->sort.size(); ++i) {
        std::memcpy(mapped + (i * made->sortStride), &made->sort[i].uniforms, sizeof(ParticleSortUniforms));
    }
    return made;
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::prepare(std::uint32_t imageIndex,
  const ParticleSettings &settings,
  const ParticleView &seen,
  const RetireSink &retire)
{
    recorded = false;
    // The renderer fills its first uniforms before it makes its stages.
    if (!device || imageIndex >= imageCount) { return; }
    if (settings.count == 0) {
        if (pool) { retireInto(retire, std::move(pool)); }
        if (!frames.empty()) { retireInto(retire, std::exchange(frames, {})); }
        clock.restart(settings);
        return;
    }
    step = clock.takeStep(settings);
    if (step.slots == 0) { return; }// The bridge failed, and logged why.
    // A new layout of emitters; one that starts over in the same buffers only zeroes them.
    if (!pool || pool->slotCount != step.slots || pool->places != step.places) {
        if (pool) { retireInto(retire, std::move(pool)); }
        pool = createPool();
    }
    if (frames.empty()) {
        frames.resize(imageCount);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            frames[i].create(device,
              debug::ObjectName("particle frame", i),
              particleFrameBytes(),
              vk::BufferUsageFlagBits::eUniformBuffer,
              vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        }
    }
    const std::vector<std::byte> uniforms = clock.frame(seen);
    std::memcpy(frames[imageIndex].getMappedData(), uniforms.data(), std::min(uniforms.size(), particleFrameBytes()));
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::writeSets(std::uint32_t imageIndex,
  const ParticlePictures &pictures)
{
    for (DescriptorSetGroup *const sets : { &simulateSets, &spriteSets }) {
        sets->writeBuffer(imageIndex, kFrameBinding, frames[imageIndex].getBuffer(), particleFrameBytes());
        sets->writeBuffer(imageIndex, kSlotsBinding, pool->slots.getBuffer(), vk::WholeSize);
        sets->writeBuffer(imageIndex, kOrderBinding, pool->order.getBuffer(), vk::WholeSize);
    }
    simulateSets.writeBuffer(imageIndex, kDrawArgsBinding, pool->drawArgs.getBuffer(), vk::WholeSize);
    simulateSets.writeBuffer(
      imageIndex, kSortStepBinding, pool->sortUniforms.getBuffer(), sizeof(ParticleSortUniforms));
    spriteSets.writeImage(imageIndex, kDepthBinding, pictures.depthView, pictures.depthLayout);
    spriteSets.writeImage(imageIndex, kFogBinding, pictures.fogView, vk::ImageLayout::eGeneral);
    spriteSets.writeImage(
      imageIndex, kFogSamplerBinding, vk::ImageView{}, vk::ImageLayout::eUndefined, pictures.fogSampler);
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::recordCommands(vk::CommandBuffer commandBuffer,
  std::uint32_t imageIndex,
  const ParticlePictures &pictures)
{
    if (!pool || imageIndex >= frames.size() || imageIndex >= spriteSets.sets().size()) {
        spdlog::error("ParticleStage::recordCommands: nothing is prepared for image {}", imageIndex);
        return;
    }
    if (!sprites) { createPipelines(); }
    writeSets(imageIndex, pictures);
    recordSimulation(commandBuffer, imageIndex);
    recordSprites(commandBuffer, imageIndex, pictures);
    recorded = true;
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::recordSimulation(vk::CommandBuffer commandBuffer,
  std::uint32_t imageIndex)
{
    // All frames share the pool, so this one waits for what the last one still reads of it.
    recordMemoryBarrier(commandBuffer,
      kCompute | kVertex | kIndirect,
      kStorageWrite,
      kTransfer | kCompute,
      vk::AccessFlagBits2::eTransferWrite | kStorageRead | kStorageWrite);
    commandBuffer.updateBuffer(pool->drawArgs.getBuffer(), 0, sizeof(kNobodyDrawn), &kNobodyDrawn);
    if (step.startsOver) { commandBuffer.fillBuffer(pool->slots.getBuffer(), 0, vk::WholeSize, 0); }
    recordMemoryBarrier(
      commandBuffer, kTransfer, vk::AccessFlagBits2::eTransferWrite, kCompute, kStorageRead | kStorageWrite);

    const auto dispatch =
      [&](vk::Pipeline pipeline, vk::PipelineLayout layout, std::uint32_t offset, std::uint32_t groups) {
          commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
          commandBuffer.bindDescriptorSets(
            vk::PipelineBindPoint::eCompute, layout, 0, 1, &simulateSets.sets()[imageIndex], 1, &offset);
          commandBuffer.dispatch(groups, 1, 1);
      };
    dispatch(simulate, simulateLayout, 0, pool->places / kSimulateGroup);
    for (std::size_t i = 0; i < pool->sort.size(); ++i) {
        // Each step reads what the one before it wrote.
        recordMemoryBarrier(commandBuffer, kCompute, kStorageWrite, kCompute, kStorageRead | kStorageWrite);
        const ParticleSortDispatch &sorting = pool->sort[i];
        dispatch(sorting.local ? sortLocal : sort,
          sorting.local ? sortLocalLayout : sortLayout,
          static_cast<std::uint32_t>(i * pool->sortStride),
          sorting.workgroups);
    }
    recordMemoryBarrier(commandBuffer,
      kCompute,
      kStorageWrite,
      kVertex | kIndirect,
      kStorageRead | vk::AccessFlagBits2::eIndirectCommandRead);
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::recordSprites(vk::CommandBuffer commandBuffer,
  std::uint32_t imageIndex,
  const ParticlePictures &pictures)
{
    constexpr vk::PipelineStageFlags2 readers =
      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;
    // Whoever wrote the picture made it visible to its readers, so this one follows them.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(pictures.picture,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal,
        readers,
        vk::AccessFlagBits2::eNone,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite));
    const vk::RenderingAttachmentInfo attachment = buildRenderingAttachmentInfo(pictures.pictureView,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eLoad,
      vk::AttachmentStoreOp::eStore);
    commandBuffer.beginRendering(
      buildRenderingInfo(pictures.extent, std::span<const vk::RenderingAttachmentInfo>(&attachment, 1), nullptr));
    setFullExtentViewportAndScissor(commandBuffer, pictures.extent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, sprites);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, spriteLayout, 0, 1, &spriteSets.sets()[imageIndex], 0, nullptr);
    commandBuffer.drawIndirect(pool->drawArgs.getBuffer(), 0, 1, sizeof(kNobodyDrawn));
    commandBuffer.endRendering();
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(pictures.picture,
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        readers,
        vk::AccessFlagBits2::eShaderSampledRead));
}

void Kataglyphis::VulkanRendererInternals::ParticleStage::frameSubmitted()
{
    if (!std::exchange(recorded, false)) { return; }
    clock.keepStep();
}

vk::DeviceSize Kataglyphis::VulkanRendererInternals::ParticleStage::bufferBytes() const
{ return pool ? pool->bytes + (frames.size() * particleFrameBytes()) : 0; }

void Kataglyphis::VulkanRendererInternals::ParticleStage::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }
    pool.reset();
    frames.clear();
    destroyPipelines();
    simulateSets.cleanUp();
    spriteSets.cleanUp();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::ParticleStage::~ParticleStage() { cleanUp(); }
