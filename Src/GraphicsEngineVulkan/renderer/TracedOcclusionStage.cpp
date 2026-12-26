module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "renderer/DenoiseView.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/TracedOcclusionUniforms.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.traced_occlusion_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.shader_helper;

namespace {
// occlusion_passes.slang's set, and the scene that ray_query_occlusion.slang binds behind it.
constexpr uint32_t kUniformsBinding = 0;
constexpr uint32_t kDepthBinding = 1;
constexpr uint32_t kFoundBinding = 2;
constexpr uint32_t kLastBinding = 3;
constexpr uint32_t kNextBinding = 4;
constexpr uint32_t kFromBinding = 5;
constexpr uint32_t kToBinding = 6;
constexpr uint32_t kSceneBinding = 7;

// A pixel of each: two shares with the normal, a view's shares, normal and depth, and two shares.
constexpr vk::DeviceSize kFoundTexel = 2 * sizeof(uint32_t);
constexpr vk::DeviceSize kViewTexel = 4 * sizeof(uint32_t);
constexpr vk::DeviceSize kSharesTexel = 2 * sizeof(uint32_t);
constexpr uint32_t kGroupEdge = 8;

constexpr vk::PipelineStageFlags2 kCompute = vk::PipelineStageFlagBits2::eComputeShader;
constexpr vk::PipelineStageFlags2 kFragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::AccessFlags2 kRead = vk::AccessFlagBits2::eShaderStorageRead;
constexpr vk::AccessFlags2 kWrite = vk::AccessFlagBits2::eShaderStorageWrite;

vk::DeviceSize pixelsOf(vk::Extent2D extent) { return vk::DeviceSize{ extent.width } * extent.height; }

// The rays, then the denoiser's passes.
uint32_t stepsPerFrame() { return 1 + Kataglyphis::VulkanRendererInternals::denoisePasses(); }
}// namespace

Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::TracedOcclusionStage() = default;

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::init(const std::shared_ptr<VulkanDevice> &in_device,
  vk::DescriptorSetLayout sceneLayout,
  uint32_t swapchainImages)
{
    device = in_device;
    unused.create(device,
      "traced occlusion off",
      kSharesTexel,
      vk::BufferUsageFlagBits::eStorageBuffer,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    if (!device->supportsHardwareAcceleratedRRT()) { return; }
    createSets(swapchainImages);
    createPipelines(sceneLayout);
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::createSets(uint32_t swapchainImages)
{
    uniforms.resize(std::size_t{ swapchainImages } * stepsPerFrame());
    for (std::size_t i = 0; i < uniforms.size(); ++i) {
        uniforms[i].create(device,
          debug::ObjectName("traced occlusion uniforms", i),
          sizeof(TracedOcclusionUniforms),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    }
    const vk::ShaderStageFlags compute = vk::ShaderStageFlagBits::eCompute;
    descriptors.addBinding(kUniformsBinding, vk::DescriptorType::eUniformBuffer, 1, compute)
      .addBinding(kDepthBinding, vk::DescriptorType::eSampledImage, 1, compute)
      .addBinding(kFoundBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kLastBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kNextBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kFromBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kToBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kSceneBinding, vk::DescriptorType::eAccelerationStructureKHR, 1, compute);
    if (!descriptors.create(device, "traced occlusion", static_cast<uint32_t>(uniforms.size()))) {
        spdlog::error("Failed to create the traced occlusion's descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D extent,
  uint32_t swapchainImages)
{
    if (uniforms.empty()) { return; }
    if (std::size_t{ swapchainImages } * stepsPerFrame() != uniforms.size()) {
        descriptors.cleanUp();
        uniforms.clear();
        createSets(swapchainImages);
    }
    if (!hasTargets() || pictures.extent == extent) { return; }
    retireInto(retire, takePictures());
    createTargets(extent);
}

bool Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::fits(vk::Extent2D extent) const
{ return !uniforms.empty() && pixelsOf(extent) * kViewTexel <= device->getMaxStorageBufferRange(); }

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::createTargets(vk::Extent2D extent)
{
    pictures = Pictures{};
    if (!fits(extent)) { return; }
    const auto create = [&](VulkanBuffer &buffer, const debug::ObjectName &name, vk::DeviceSize texel) {
        buffer.create(device,
          name,
          pixelsOf(extent) * texel,
          vk::BufferUsageFlagBits::eStorageBuffer,
          vk::MemoryPropertyFlagBits::eDeviceLocal);
    };
    create(pictures.found, "traced occlusion found", kFoundTexel);
    for (std::size_t i = 0; i < pictures.views.size(); ++i) {
        create(pictures.views[i], debug::ObjectName("traced occlusion view", i), kViewTexel);
        create(pictures.shares[i], debug::ObjectName("traced occlusion shares", i), kSharesTexel);
    }
    pictures.extent = extent;
}

auto Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::takePictures() -> Pictures
{ return std::exchange(pictures, Pictures{}); }

vk::DeviceSize Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::targetBytes() const
{ return pixelsOf(pictures.extent) * (kFoundTexel + (2 * (kViewTexel + kSharesTexel))); }

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::createPipelines(vk::DescriptorSetLayout sceneLayout)
{
    const std::array<vk::DescriptorSetLayout, 2> layouts = { sceneLayout, descriptors.getLayout() };
    const auto build = [&](const std::string &entry,
                         std::span<const vk::DescriptorSetLayout> sets,
                         vk::PipelineLayout &layout,
                         vk::Pipeline &pipeline) {
        const ComputePipelineHandles handles =
          createComputePipeline(device, "Resources/ShadersSlang/build/spirv/" + entry + ".spv", sets);
        layout = handles.layout;
        pipeline = handles.pipeline;
    };
    const std::span<const vk::DescriptorSetLayout> own = std::span(layouts).last(1);
    build("raytracing/ray_query_occlusion.occlusion_rays_main", layouts, raysLayout, raysPipeline);
    build("tracer/occlusion_passes.cs_join", own, joinLayout, joinPipeline);
    build("tracer/occlusion_passes.cs_filter", own, filterLayout, filterPipeline);
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::destroyPipelines()
{
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, raysPipeline, raysLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, joinPipeline, joinLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, filterPipeline, filterLayout);
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::shaderHotReload(vk::DescriptorSetLayout sceneLayout)
{
    if (uniforms.empty()) { return; }
    destroyPipelines();
    createPipelines(sceneLayout);
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::startFrame(const Frame &frame)
{
    const Query &last = pictures.query;
    // A share that nobody traced holds no samples, only as many as the other one.
    const bool goes_on = pictures.lastRays > 0 && last.tracesSun() == frame.query.tracesSun()
                         && last.tracesSky() == frame.query.tracesSky();
    if (!goes_on) {
        pictures.framesSinceChange = std::numeric_limits<uint32_t>::max();
    } else if (last != frame.query) {
        pictures.framesSinceChange = 0;
    } else if (pictures.framesSinceChange < std::numeric_limits<uint32_t>::max()) {
        ++pictures.framesSinceChange;
    }
    pictures.view.start(frame.viewProjection, goes_on, pictures.lastRays);
    pictures.query = frame.query;
    pictures.lastRays = std::max(frame.rays, 1U);
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::writeSet(uint32_t set,
  uint32_t step,
  vk::ImageView depth,
  const vk::AccelerationStructureKHR &tlas)
{
    const uint32_t written = pictures.view.written();
    // Behind the rays the join writes the first shares, and each pass of the filter those its predecessor did not.
    const uint32_t to = (step + 1U) % 2U;
    descriptors.writeBuffer(set, kUniformsBinding, uniforms[set].getBuffer(), sizeof(TracedOcclusionUniforms));
    descriptors.writeImage(set, kDepthBinding, depth, vk::ImageLayout::eShaderReadOnlyOptimal);
    descriptors.writeBuffer(set, kFoundBinding, pictures.found.getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kLastBinding, pictures.views[1U - written].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kNextBinding, pictures.views[written].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kFromBinding, pictures.shares[1U - to].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(set, kToBinding, pictures.shares[to].getBuffer(), vk::WholeSize);
    descriptors.writeAccelerationStructure(set, kSceneBinding, tlas);
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::recordCommands(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  vk::DescriptorSet sceneSet,
  vk::ImageView depth,
  const vk::AccelerationStructureKHR &tlas,
  const Frame &frame)
{
    const uint32_t steps = stepsPerFrame();
    const uint32_t first = imageIndex * steps;
    if (!hasTargets() || std::size_t{ first } + steps > descriptors.sets().size()) {
        spdlog::error("TracedOcclusionStage::recordCommands: no set or pictures for image {}", imageIndex);
        return;
    }
    startFrame(frame);
    const glm::uvec2 size{ pictures.extent.width, pictures.extent.height };
    // The last frame's lighting read the shares, and its passes wrote what these go on from.
    recordMemoryBarrier(commandBuffer, kCompute | kFragment, kWrite, kCompute, kRead | kWrite);
    for (uint32_t step = 0; step < steps; ++step) {
        const bool rays = step == 0;
        const uint32_t set = first + step;
        const TracedOcclusionUniforms values{
            .view = pictures.view.uniforms(size, pictures.lastRays, rays ? 0U : step - 1U),
            .sun = frame.query.sun,
            .sky = glm::vec4(frame.query.skyReach, frame.farthestDepth, 0.0F, 0.0F),
            .drawn = glm::uvec4(pictures.view.stream() - 1U, pictures.framesSinceChange, 0U, 0U),
        };
        std::memcpy(uniforms[set].getMappedData(), &values, sizeof(values));
        writeSet(set, step, depth, tlas);

        const bool joins = step == 1;
        const vk::PipelineLayout layout = rays ? raysLayout : (joins ? joinLayout : filterLayout);
        commandBuffer.bindPipeline(
          vk::PipelineBindPoint::eCompute, rays ? raysPipeline : (joins ? joinPipeline : filterPipeline));
        const std::array<vk::DescriptorSet, 2> sets = { sceneSet, descriptors.sets()[set] };
        const std::span<const vk::DescriptorSet> bound = rays ? std::span(sets) : std::span(sets).last(1);
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eCompute, layout, 0, static_cast<uint32_t>(bound.size()), bound.data(), 0, nullptr);
        commandBuffer.dispatch((size.x + kGroupEdge - 1) / kGroupEdge, (size.y + kGroupEdge - 1) / kGroupEdge, 1);
        // Each step reads what the one before it wrote, and the lighting what the last one did.
        const bool lights_next = step + 1U == steps;
        recordMemoryBarrier(
          commandBuffer, kCompute, kWrite, lights_next ? kFragment : kCompute, lights_next ? kRead : kRead | kWrite);
    }
}

void Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::cleanUp()
{
    if (!device) { return; }

    destroyPipelines();
    descriptors.cleanUp();
    uniforms.clear();
    pictures = Pictures{};
    unused.cleanUp();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::~TracedOcclusionStage() { cleanUp(); }
