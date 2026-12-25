module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "renderer/DenoiseUniforms.hpp"
#include "renderer/DenoiseView.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.denoise_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.shader_helper;

namespace {
// denoise_passes.slang's set 0, and the picture that denoise_show.slang writes behind it.
constexpr uint32_t kUniformsBinding = 0;
constexpr uint32_t kTracedBinding = 1;
constexpr uint32_t kLastBinding = 2;
constexpr uint32_t kNextBinding = 3;
constexpr uint32_t kFromBinding = 4;
constexpr uint32_t kToBinding = 5;
constexpr uint32_t kImageBinding = 6;

// A pixel of each: four floats a picture, a view's light, normal and depth, and a light.
constexpr vk::DeviceSize kTracedTexel = 4 * sizeof(float);
constexpr vk::DeviceSize kViewTexel = 4 * sizeof(uint32_t);
constexpr vk::DeviceSize kLightTexel = 2 * sizeof(uint32_t);
constexpr uint32_t kGroupEdge = 8;

constexpr vk::PipelineStageFlags2 kCompute = vk::PipelineStageFlagBits2::eComputeShader;
constexpr vk::PipelineStageFlags2 kReaders = vk::PipelineStageFlagBits2::eFragmentShader | kCompute;
constexpr vk::AccessFlags2 kWrite = vk::AccessFlagBits2::eShaderStorageWrite;
constexpr vk::AccessFlags2 kReadWrite = vk::AccessFlagBits2::eShaderStorageRead | kWrite;

vk::DeviceSize pixelsOf(vk::Extent2D extent) { return vk::DeviceSize{ extent.width } * extent.height; }

vk::DeviceSize tracedBytes(vk::Extent2D extent)
{ return pixelsOf(extent) * kTracedTexel * Kataglyphis::VulkanRendererInternals::denoisePictures(); }

// The passes and, behind them, the one that shows what they found.
uint32_t stepsPerFrame() { return Kataglyphis::VulkanRendererInternals::denoisePasses() + 1; }
}// namespace

Kataglyphis::VulkanRendererInternals::DenoiseStage::DenoiseStage() = default;

void Kataglyphis::VulkanRendererInternals::DenoiseStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t swapchainImages)
{
    device = in_device;
    unused.create(device,
      "denoiser off",
      kTracedTexel,
      vk::BufferUsageFlagBits::eStorageBuffer,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    createSets(swapchainImages);
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::createSets(uint32_t swapchainImages)
{
    uniforms.resize(std::size_t{ swapchainImages } * stepsPerFrame());
    for (std::size_t i = 0; i < uniforms.size(); ++i) {
        uniforms[i].create(device,
          debug::ObjectName("denoiser uniforms", i),
          sizeof(DenoiseUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    const vk::ShaderStageFlags compute = vk::ShaderStageFlagBits::eCompute;
    descriptors.addBinding(kUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, compute)
      .addBinding(kTracedBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kLastBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kNextBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kFromBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kToBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kImageBinding, vk::DescriptorType::eStorageImage, 1, compute);
    if (!descriptors.create(device, "denoiser", static_cast<uint32_t>(uniforms.size()))) {
        spdlog::error("Failed to create the denoiser's descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D extent,
  uint32_t swapchainImages)
{
    if (std::size_t{ swapchainImages } * stepsPerFrame() != uniforms.size()) {
        descriptors.cleanUp();
        uniforms.clear();
        createSets(swapchainImages);
    }
    if (!hasTargets() || pictures.extent == extent) { return; }
    retireInto(retire, takePictures());
    createTargets(extent);
}

bool Kataglyphis::VulkanRendererInternals::DenoiseStage::fits(vk::Extent2D extent) const
{ return tracedBytes(extent) <= device->getMaxStorageBufferRange(); }

void Kataglyphis::VulkanRendererInternals::DenoiseStage::createTargets(vk::Extent2D extent)
{
    pictures = Pictures{};
    if (!fits(extent)) { return; }
    const auto create = [&](VulkanBuffer &buffer, const debug::ObjectName &name, vk::DeviceSize bytes) {
        buffer.create(
          device, name, bytes, vk::BufferUsageFlagBits::eStorageBuffer, vk::MemoryPropertyFlagBits::eDeviceLocal);
    };
    create(pictures.traced, "denoiser traced", tracedBytes(extent));
    for (std::size_t i = 0; i < pictures.views.size(); ++i) {
        create(pictures.views[i], debug::ObjectName("denoiser view", i), pixelsOf(extent) * kViewTexel);
        create(pictures.lights[i], debug::ObjectName("denoiser light", i), pixelsOf(extent) * kLightTexel);
    }
    pictures.extent = extent;
}

auto Kataglyphis::VulkanRendererInternals::DenoiseStage::takePictures() -> Pictures
{ return std::exchange(pictures, Pictures{}); }

vk::DeviceSize Kataglyphis::VulkanRendererInternals::DenoiseStage::targetBytes() const
{
    if (!hasTargets()) { return 0; }
    return tracedBytes(pictures.extent) + (2 * pixelsOf(pictures.extent) * (kViewTexel + kLightTexel));
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::createPipelines()
{
    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const auto build = [&](const std::string &entry, vk::PipelineLayout &layout, vk::Pipeline &pipeline) {
        const ComputePipelineHandles handles =
          createComputePipeline(device, "Resources/ShadersSlang/build/spirv/" + entry + ".spv", layouts);
        layout = handles.layout;
        pipeline = handles.pipeline;
    };
    build("tracer/denoise_passes.cs_join", joinLayout, joinPipeline);
    build("tracer/denoise_passes.cs_filter", filterLayout, filterPipeline);
    build("path_tracing/denoise_show.denoise_show_main", showLayout, showPipeline);
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::destroyPipelines()
{
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, joinPipeline, joinLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, filterPipeline, filterLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, showPipeline, showLayout);
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::shaderHotReload()
{
    destroyPipelines();
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::writeSet(uint32_t set, uint32_t pass, vk::ImageView imageView)
{
    const uint32_t written = pictures.view.written();
    // The join writes the first light, and each pass of the filter the one its predecessor did not.
    const uint32_t to = pass % 2U;
    descriptors.writeBuffer(set, kUniformsBinding, uniforms[set].getBuffer(), sizeof(DenoiseUniforms));
    descriptors.writeBuffer(set, kTracedBinding, pictures.traced.getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kLastBinding, pictures.views[1U - written].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kNextBinding, pictures.views[written].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kFromBinding, pictures.lights[1U - to].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kToBinding, pictures.lights[to].getBuffer(), vk::WholeSize);
    descriptors.writeImage(set, kImageBinding, imageView, vk::ImageLayout::eGeneral);
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  vk::Image image,
  vk::ImageView imageView,
  uint64_t samples)
{
    const uint32_t steps = stepsPerFrame();
    const uint32_t first = imageIndex * steps;
    if (!hasTargets() || std::size_t{ first } + steps > descriptors.sets().size()) {
        spdlog::error("DenoiseStage::recordCommands: no set or pictures for image {}", imageIndex);
        return;
    }
    // UNDEFINED: the last step writes every pixel. The path tracer released the picture to the same stages.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eGeneral,
        kReaders,
        vk::AccessFlagBits2::eNone,
        kCompute,
        kWrite));
    const glm::uvec2 size{ pictures.extent.width, pictures.extent.height };
    for (uint32_t step = 0; step < steps; ++step) {
        const uint32_t set = first + step;
        const bool shows = step + 1U == steps;
        const DenoiseUniforms values = pictures.view.uniforms(size, samples, shows ? 0U : step);
        std::memcpy(uniforms[set].getMappedData(), &values, sizeof(values));
        writeSet(set, step, imageView);

        // Each step reads what the path tracer, the last frame or the step before it wrote.
        recordMemoryBarrier(commandBuffer, kCompute, kWrite, kCompute, kReadWrite);
        const bool joins = step == 0;
        const vk::PipelineLayout layout = shows ? showLayout : (joins ? joinLayout : filterLayout);
        commandBuffer.bindPipeline(
          vk::PipelineBindPoint::eCompute, shows ? showPipeline : (joins ? joinPipeline : filterPipeline));
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eCompute, layout, 0, 1, &descriptors.sets()[set], 0, nullptr);
        commandBuffer.dispatch((size.x + kGroupEdge - 1) / kGroupEdge, (size.y + kGroupEdge - 1) / kGroupEdge, 1);
    }
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(image,
        vk::ImageLayout::eGeneral,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        kCompute,
        kWrite,
        kReaders,
        vk::AccessFlagBits2::eShaderSampledRead));
}

void Kataglyphis::VulkanRendererInternals::DenoiseStage::cleanUp()
{
    // Idempotent, and a no-op when init() never ran (the device traces no rays).
    if (!device) { return; }

    destroyPipelines();
    descriptors.cleanUp();
    uniforms.clear();
    pictures = Pictures{};
    unused.cleanUp();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::DenoiseStage::~DenoiseStage() { cleanUp(); }
