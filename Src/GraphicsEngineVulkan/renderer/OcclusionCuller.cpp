module;
#include <memory>

#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "common/FormatHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "environment.hpp"
#include "oxidant_bridge/occlusion.h"
#include "renderer/CullUniforms.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include "scene/MeshInstances.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

module kataglyphis.vulkan.occlusion_culler;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.hi_z_pyramid;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.vertex;

namespace {
namespace bridge = kataglyphis::oxidant::occlusion;

// occlusion_cull.slang's set 0.
constexpr uint32_t kFrameBinding = 0;
constexpr uint32_t kRecordsBinding = 1;
constexpr uint32_t kShownBinding = 2;
constexpr uint32_t kArgumentsBinding = 3;
constexpr uint32_t kCountsBinding = 4;
constexpr uint32_t kTallyBinding = 5;
constexpr uint32_t kPyramidBinding = 6;

constexpr vk::DeviceSize kArgumentsStride = sizeof(vk::DrawIndexedIndirectCommand);
constexpr vk::DeviceSize kTallyBytes = sizeof(Kataglyphis::VulkanRendererInternals::CullCounts);

constexpr vk::PipelineStageFlags2 kCompute = vk::PipelineStageFlagBits2::eComputeShader;
constexpr vk::PipelineStageFlags2 kIndirect = vk::PipelineStageFlagBits2::eDrawIndirect;
constexpr vk::PipelineStageFlags2 kTransfer = vk::PipelineStageFlagBits2::eTransfer;
constexpr vk::AccessFlags2 kStorageWrite = vk::AccessFlagBits2::eShaderStorageWrite;
constexpr vk::AccessFlags2 kStorageReadWrite = vk::AccessFlagBits2::eShaderStorageRead | kStorageWrite;

// The most places a mesh is drawn at by a record each; KATAGLYPHIS_CULLED_PLACES sets another number.
constexpr vk::DeviceSize kMostPlaces = 1024;

// The number the shared plan tells pipeline states apart by: a bit for the cull mode, one for the front face.
constexpr uint32_t kBothSides = 1U;
constexpr uint32_t kClockwise = 2U;

uint32_t stateOf(const Kataglyphis::VulkanRendererInternals::MeshCulling &culling)
{
    return (culling.mode == vk::CullModeFlagBits::eNone ? kBothSides : 0U)
           | (culling.frontFace == vk::FrontFace::eClockwise ? kClockwise : 0U);
}

Kataglyphis::VulkanRendererInternals::MeshCulling cullingOf(uint32_t state)
{
    return { .mode = (state & kBothSides) != 0U ? vk::CullModeFlagBits::eNone : vk::CullModeFlagBits::eBack,
        .frontFace = (state & kClockwise) != 0U ? vk::FrontFace::eClockwise : vk::FrontFace::eCounterClockwise };
}

// The number a test or a user gives in `variable`.
std::optional<vk::DeviceSize> numberIn(const char *variable)
{
    const std::string value = antfrastructure::environment::variable(variable).value_or(std::string());
    vk::DeviceSize number = 0;
    const std::from_chars_result read = std::from_chars(value.data(), value.data() + value.size(), number);
    return read.ec == std::errc{} ? std::optional(number) : std::nullopt;
}

// `bytes`, or what `variable` holds the device down to.
vk::DeviceSize atMost(vk::DeviceSize bytes, const char *variable)
{ return std::min(bytes, numberIn(variable).value_or(bytes)); }

// All passes and frames in flight share the lists: this waits out what last drew from them or copied their counts.
void recordListsReused(vk::CommandBuffer commandBuffer)
{
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      kIndirect | kCompute | kTransfer,
      kStorageWrite | vk::AccessFlagBits2::eTransferWrite,
      kCompute | kTransfer,
      kStorageReadWrite | vk::AccessFlagBits2::eTransferWrite);
}

uint32_t clampedToU32(vk::DeviceSize number)
{ return static_cast<uint32_t>(std::min<vk::DeviceSize>(number, std::numeric_limits<uint32_t>::max())); }

// Where a mesh of a model stands at one of its places.
glm::mat4 placedAt(const Kataglyphis::Mesh &mesh, const glm::mat4 &model, uint32_t place)
{
    const std::span<const glm::mat4> places = mesh.getInstances().places;
    return places.empty() ? model : model * places[place];
}

// `largest` bytes of each merged buffer at most; what does not fit the CPU draws.
bridge::DrawPlan planWithin(const std::vector<bridge::MeshDraw> &meshes, vk::DeviceSize largest, uint32_t maxRun)
{
    return bridge::plan_draws(rust::Slice<const bridge::MeshDraw>(meshes.data(), meshes.size()),
      clampedToU32(largest / sizeof(Vertex)),
      clampedToU32(largest / sizeof(uint32_t)),
      maxRun,
      clampedToU32(numberIn("KATAGLYPHIS_CULLED_PLACES").value_or(kMostPlaces)));
}
}// namespace

Kataglyphis::VulkanRendererInternals::OcclusionCuller::OcclusionCuller() = default;

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t swapchainImages)
{
    device = in_device;
    // A 24-bit depth rounds by more than box_cull.slang's margin allows for.
    isSupported = device->indirectDraws() != IndirectDraws::None
                  && chooseDepthFormat(device->getPhysicalDevice()) != vk::Format::eD24UnormS8Uint;
    if (!isSupported) { return; }
    pyramid.init(device, swapchainImages);
    createFrameResources(swapchainImages);
    createPipelines();
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::createFrameResources(uint32_t swapchainImages)
{
    descriptors.cleanUp();
    frames.clear();
    frames.resize(swapchainImages);
    readbacks.clear();
    readbacks.resize(swapchainImages);
    countsWritten.assign(swapchainImages, false);
    const vk::MemoryPropertyFlags host =
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        frames[i].create(device,
          debug::ObjectName("culling view", i),
          sizeof(CullFrame),
          vk::BufferUsageFlagBits::eUniformBuffer,
          host);
        readbacks[i].create(
          device, debug::ObjectName("culling readback", i), kTallyBytes, vk::BufferUsageFlagBits::eTransferDst, host);
    }
    const vk::ShaderStageFlags compute = vk::ShaderStageFlagBits::eCompute;
    descriptors.addBinding(kFrameBinding, vk::DescriptorType::eUniformBuffer, 1, compute)
      .addBinding(kRecordsBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kShownBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kArgumentsBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kCountsBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kTallyBinding, vk::DescriptorType::eStorageBuffer, 1, compute)
      .addBinding(kPyramidBinding, vk::DescriptorType::eSampledImage, 1, compute);
    if (!descriptors.create(device, "occlusion culling", swapchainImages)) {
        spdlog::error("Failed to create the occlusion culling's descriptor resources!");
    }
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D depthExtent,
  uint32_t swapchainImages)
{
    if (!isSupported) { return; }
    pyramid.recreateFrameResources(retire, depthExtent, swapchainImages);
    if (swapchainImages == imageCount()) { return; }
    createFrameResources(swapchainImages);
    if (draws) { createRecordBuffers(*draws); }
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::createPipelines()
{
    const std::string slang_spv_dir = "Resources/ShadersSlang/build/spirv/culling/";
    const std::array<vk::DescriptorSetLayout, 1> layouts = { descriptors.getLayout() };
    const ComputePipelineHandles early =
      createComputePipeline(device, slang_spv_dir + "occlusion_cull.early_main.spv", layouts);
    const ComputePipelineHandles late =
      createComputePipeline(device, slang_spv_dir + "occlusion_cull.late_main.spv", layouts);
    const ComputePipelineHandles rest =
      createComputePipeline(device, slang_spv_dir + "occlusion_cull.rest_main.spv", layouts);
    earlyLayout = early.layout;
    earlyPipeline = early.pipeline;
    lateLayout = late.layout;
    latePipeline = late.pipeline;
    restLayout = rest.layout;
    restPipeline = rest.pipeline;
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::destroyPipelines()
{
    const vk::Device logical = device->getLogicalDevice();
    Kataglyphis::destroyPipelineAndLayout(logical, earlyPipeline, earlyLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, latePipeline, lateLayout);
    Kataglyphis::destroyPipelineAndLayout(logical, restPipeline, restLayout);
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::shaderHotReload()
{
    if (!isSupported) { return; }
    pyramid.shaderHotReload();
    destroyPipelines();
    createPipelines();
}

auto Kataglyphis::VulkanRendererInternals::OcclusionCuller::meshesOf(Scene &scene) -> std::vector<SceneMesh>
{
    std::vector<SceneMesh> meshes;
    for (uint32_t m = 0; m < scene.getModelCount(); ++m) {
        Model *const model = scene.findModel(m);
        const uint32_t mesh_count = scene.getMeshCount(m);
        // The last ones, whose vertices a clip writes every frame.
        const uint32_t posed = model != nullptr ? model->getPosedMeshCount() : 0;
        const vk::FrontFace model_face = modelFrontFace(scene.getModelMatrix(m));
        for (uint32_t k = 0; k < mesh_count; ++k) {
            SceneMesh &entry = meshes.emplace_back();
            entry.model = m;
            entry.mesh = k;
            Mesh *const mesh = scene.findMesh(m, k);
            if (mesh == nullptr) { continue; }
            const MeshInstances &instances = mesh->getInstances();
            entry.places = static_cast<uint32_t>(std::max<std::size_t>(instances.places.size(), 1));
            entry.mirrored = static_cast<uint32_t>(instances.places.size() - instances.kept);
            entry.placeRows = instances.rows;
            // Drawn by nobody here, yet counted: BLEND waits for the sorted pass.
            if (mesh->isAlphaBlended() || !mesh->getVertexBuffer()) { continue; }
            // Glass is no part of the depth that hides, and waits for the picture behind it.
            entry.glass = mesh->isGlass();
            entry.gpuDriven = k + posed < mesh_count && !entry.glass;
            entry.culling = meshCulling(mesh, model_face);
            entry.vertexCount = mesh->getStoredVertexCount();
            entry.indexCount = mesh->getStoredIndexCount();
            entry.vertices = mesh->getVertexBuffer();
            entry.indices = mesh->getIndexBuffer();
        }
    }
    return meshes;
}

vk::DeviceSize Kataglyphis::VulkanRendererInternals::OcclusionCuller::freeGeometryMemory() const
{ return atMost(device->freeDeviceMemory(), "KATAGLYPHIS_CULLED_GEOMETRY_BYTES"); }

bool Kataglyphis::VulkanRendererInternals::OcclusionCuller::createGeometry(SceneDraws &made,
  vk::DeviceSize vertexBytes,
  vk::DeviceSize indexBytes) const
{
    const vk::DeviceSize free = freeGeometryMemory();
    const vk::MemoryPropertyFlags local = vk::MemoryPropertyFlagBits::eDeviceLocal;
    const vk::BufferUsageFlags filled = vk::BufferUsageFlagBits::eTransferDst;
    if (vertexBytes + indexBytes <= free
        && made.vertices.tryCreate(
          device, "culled vertices", vertexBytes, vk::BufferUsageFlagBits::eVertexBuffer | filled, local)
        && made.indices.tryCreate(
          device, "culled indices", indexBytes, vk::BufferUsageFlagBits::eIndexBuffer | filled, local)) {
        return true;
    }
    made.vertices.cleanUp();
    // An allocation that failed although the estimate had room for it waits for more.
    made.roomNeeded = std::max(vertexBytes + indexBytes, free + 1);
    spdlog::warn("Occlusion culling waits for {} MiB of free device memory; until then the CPU draws the scene",
      (made.roomNeeded >> 20U) + 1U);
    return false;
}

auto Kataglyphis::VulkanRendererInternals::OcclusionCuller::planDraws(std::vector<SceneMesh> &&meshes) const
  -> std::unique_ptr<SceneDraws>
{
    auto made = std::make_unique<SceneDraws>();
    made->meshes = std::move(meshes);
    std::vector<bridge::MeshDraw> asked;
    asked.reserve(made->meshes.size());
    for (const SceneMesh &mesh : made->meshes) {
        asked.push_back(bridge::MeshDraw{ .state = stateOf(mesh.culling),
          .mirrored_state = stateOf(mesh.culling) ^ kClockwise,
          .gpu_driven = mesh.gpuDriven,
          .vertices = mesh.vertexCount,
          .indices = mesh.indexCount,
          .places = mesh.places,
          .mirrored = mesh.mirrored });
    }
    const uint32_t max_run = device->getMaxDrawIndirectCount();
    const vk::DeviceSize largest = atMost(device->getMaxBufferBytes(), "KATAGLYPHIS_CULLED_BUFFER_BYTES");
    bridge::DrawPlan plan = planWithin(asked, largest, max_run);
    const vk::DeviceSize vertex_bytes = vk::DeviceSize{ plan.vertices } * sizeof(Vertex);
    const vk::DeviceSize index_bytes = vk::DeviceSize{ plan.indices } * sizeof(uint32_t);
    if (!plan.draws.empty()) {
        if (createGeometry(*made, vertex_bytes, index_bytes)) {
            made->geometryBytes = vertex_bytes + index_bytes;
        } else {
            plan = planWithin(asked, 0, max_run);
        }
    }

    for (const bridge::DrawStep &step : plan.steps) {
        made->steps.push_back(Step{ .gpuDriven = step.gpu_driven,
          .culling = cullingOf(step.state),
          .first = step.first,
          .count = step.count,
          .run = made->runs });
        if (step.gpu_driven) { ++made->runs; }
    }
    if (plan.draws.empty()) { return made; }
    for (const Step &step : made->steps) {
        if (!step.gpuDriven) { continue; }
        for (uint32_t slot = 0; slot < step.count; ++slot) {
            const bridge::PlannedDraw &draw = plan.draws[std::size_t{ step.first } + slot];
            const SceneMesh &mesh = made->meshes[draw.mesh];
            CulledDraw record{};
            record.vertex_offset = draw.vertex_offset;
            record.object_index = draw.mesh;
            record.run = step.run;
            record.slot = slot;
            if (mesh.placeRows != 0) {
                record.place = mesh.placeRows + draw.place * kInstanceRowsBytes;
                record.placed = 1;
            }
            made->records.push_back(record);
            made->sources.push_back(RecordSource{ .place = draw.place, .firstIndex = draw.first_index });
        }
    }

    const vk::MemoryPropertyFlags local = vk::MemoryPropertyFlagBits::eDeviceLocal;
    const vk::BufferUsageFlags filled = vk::BufferUsageFlagBits::eTransferDst;
    const vk::BufferUsageFlags storage = vk::BufferUsageFlagBits::eStorageBuffer;
    const vk::DeviceSize records = made->records.size();
    made->shown.create(device, "draws shown", records * sizeof(uint32_t), storage | filled, local);
    // A test copies them out.
    made->arguments.create(device,
      "culled draw arguments",
      kDrawLists * records * kArgumentsStride,
      storage | vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eTransferSrc,
      local);
    made->counts.create(device,
      "culled draw counts",
      vk::DeviceSize{ kDrawLists } * made->runs * sizeof(uint32_t),
      storage | vk::BufferUsageFlagBits::eIndirectBuffer | filled,
      local);
    made->tally.create(
      device, "culling tally", kTallyBytes, storage | filled | vk::BufferUsageFlagBits::eTransferSrc, local);
    createRecordBuffers(*made);
    return made;
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::createRecordBuffers(SceneDraws &made) const
{
    made.recordBuffers.clear();
    made.recordRevisions.assign(imageCount(), 0);
    if (made.records.empty()) { return; }
    made.recordBuffers.resize(imageCount());
    for (std::size_t i = 0; i < made.recordBuffers.size(); ++i) {
        // Every vertex reads its draw's, so in the GPU's own memory where the CPU can write that.
        made.recordBuffers[i].create(device,
          debug::ObjectName("culled draws", i),
          made.records.size() * sizeof(CulledDraw),
          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
          vk::MemoryAllocateFlagBits::eDeviceAddress,
          vk::MemoryPropertyFlagBits::eDeviceLocal);
    }
}

std::shared_ptr<void> Kataglyphis::VulkanRendererInternals::OcclusionCuller::prepare(Scene &scene,
  vk::Extent2D depthExtent,
  std::uint64_t sceneChanges)
{
    if (!isSupported) { return nullptr; }
    using Replaced = std::array<std::shared_ptr<void>, 2>;
    Replaced replaced{};
    const auto same = [](const SceneMesh &a, const SceneMesh &b) {
        // A clip may turn a posed mesh's winding, which the CPU reads anew for each draw.
        return a.model == b.model && a.mesh == b.mesh && a.gpuDriven == b.gpuDriven && a.glass == b.glass
               && a.places == b.places && a.mirrored == b.mirrored && a.placeRows == b.placeRows
               && (!a.gpuDriven || stateOf(a.culling) == stateOf(b.culling)) && a.vertexCount == b.vertexCount
               && a.indexCount == b.indexCount && a.vertices == b.vertices && a.indices == b.indices;
    };
    // A plan that found no room is made again once there is.
    const bool anew = planStale || !draws || (draws->roomNeeded > 0 && draws->roomNeeded <= freeGeometryMemory());
    if (anew || plannedChanges != sceneChanges) {
        plannedChanges = sceneChanges;
        std::vector<SceneMesh> meshes = meshesOf(scene);
        if (anew || !std::equal(meshes.begin(), meshes.end(), draws->meshes.begin(), draws->meshes.end(), same)) {
            replaced[0] = std::shared_ptr<void>(std::move(draws));
            draws = planDraws(std::move(meshes));
            planStale = false;
        }
    }
    if (draws->records.empty()) {
        replaced[1] = pyramid.takePicture();
    } else if (pyramid.depthExtent() != depthExtent) {
        replaced[1] = pyramid.takePicture();
        pyramid.createPicture(depthExtent);
    }
    if (!replaced[0] && !replaced[1]) { return nullptr; }
    return std::make_shared<Replaced>(std::move(replaced));
}

std::shared_ptr<void> Kataglyphis::VulkanRendererInternals::OcclusionCuller::release()
{
    using Replaced = std::array<std::shared_ptr<void>, 2>;
    if (!draws && pyramid.depthExtent().width == 0) { return nullptr; }
    countsWritten.assign(countsWritten.size(), false);
    return std::make_shared<Replaced>(Replaced{ std::shared_ptr<void>(std::move(draws)), pyramid.takePicture() });
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::updateRecords(Scene &scene,
  const std::optional<LodView> &lod) const
{
    bool changed = false;
    for (std::size_t i = 0; i < draws->records.size(); ++i) {
        CulledDraw &record = draws->records[i];
        const RecordSource &source = draws->sources[i];
        const SceneMesh &drawn = draws->meshes[record.object_index];
        const Mesh *const mesh = scene.findMesh(drawn.model, drawn.mesh);
        const glm::mat4 model = scene.getModelMatrix(drawn.model);
        if (draws->revision == 0 || record.model != model) {
            // The box the CPU's path culls a place by; unknown for a mesh that is gone.
            const AABB box = mesh != nullptr ? transformAABB(placedAt(*mesh, model, source.place), mesh->getOwnBounds())
                                             : AABB{ glm::vec3(1.0F), glm::vec3(-1.0F) };
            record.model = model;
            record.box_min = box.min;
            record.box_max = box.max;
            changed = true;
        }
        if (mesh == nullptr) { continue; }
        const AABB box{ record.box_min, record.box_max };
        const uint32_t level = lod.has_value() ? levelOf(lod, *mesh, placedAt(*mesh, model, source.place), box) : 0;
        const MeshSlice slice = mesh->getSlice(level);
        // No two levels start at one index, and the first frame finds no count.
        if (record.index_count != slice.indexCount || record.first_index != source.firstIndex + slice.firstIndex) {
            record.index_count = slice.indexCount;
            record.first_index = source.firstIndex + slice.firstIndex;
            record.first_triangle = slice.firstTriangle;
            changed = true;
        }
    }
    if (changed) { ++draws->revision; }
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::writeSet(uint32_t imageIndex)
{
    descriptors.writeBuffer(imageIndex, kFrameBinding, frames[imageIndex].getBuffer(), sizeof(CullFrame));
    descriptors.writeBuffer(imageIndex, kRecordsBinding, draws->recordBuffers[imageIndex].getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(imageIndex, kShownBinding, draws->shown.getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(imageIndex, kArgumentsBinding, draws->arguments.getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(imageIndex, kCountsBinding, draws->counts.getBuffer(), vk::WholeSize);
    descriptors.writeBuffer(imageIndex, kTallyBinding, draws->tally.getBuffer(), vk::WholeSize);
    descriptors.writeImage(imageIndex, kPyramidBinding, pyramid.view(), vk::ImageLayout::eGeneral);
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::recordFill(vk::CommandBuffer commandBuffer) const
{
    // The upload queue handed the meshes to the graphics queue, whichever stage first reads them there.
    recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eMemoryWrite,
      kTransfer,
      vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite);
    std::optional<uint32_t> copied;
    for (std::size_t i = 0; i < draws->records.size(); ++i) {
        const CulledDraw &record = draws->records[i];
        // The records of one mesh follow each other and share its geometry.
        if (copied == record.object_index) { continue; }
        copied = record.object_index;
        const SceneMesh &mesh = draws->meshes[record.object_index];
        const vk::BufferCopy vertices{ 0,
            static_cast<vk::DeviceSize>(record.vertex_offset) * sizeof(Vertex),
            vk::DeviceSize{ mesh.vertexCount } * sizeof(Vertex) };
        commandBuffer.copyBuffer(mesh.vertices, draws->vertices.getBuffer(), 1, &vertices);
        const vk::BufferCopy indices{ 0,
            vk::DeviceSize{ draws->sources[i].firstIndex } * sizeof(uint32_t),
            vk::DeviceSize{ mesh.indexCount } * sizeof(uint32_t) };
        commandBuffer.copyBuffer(mesh.indices, draws->indices.getBuffer(), 1, &indices);
    }
    // Nothing was shown yet, so this frame's second half draws whatever is in view.
    commandBuffer.fillBuffer(draws->shown.getBuffer(), 0, vk::WholeSize, 0);
    recordMemoryBarrier(commandBuffer,
      kTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eVertexInput,
      vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eIndexRead);
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::recordDispatch(vk::CommandBuffer commandBuffer,
  vk::Pipeline pipeline,
  vk::PipelineLayout layout) const
{
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute, layout, 0, 1, &descriptors.sets()[frameImage], 0, nullptr);
    commandBuffer.dispatch((drawCount() + kCullWorkgroupSize - 1) / kCullWorkgroupSize, 1, 1);
}

bool Kataglyphis::VulkanRendererInternals::OcclusionCuller::beginFrame(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  Scene &scene,
  const glm::mat4 &viewProjection,
  const std::optional<FrustumPlanes> &frustum,
  const std::optional<LodView> &lod)
{
    if (!active() || imageIndex >= imageCount() || imageIndex >= descriptors.sets().size()) { return false; }
    frameImage = imageIndex;
    passCulled = false;
    debug::ScopedCmdLabel const label(commandBuffer, "occlusion cull", { 0.35F, 0.55F, 0.35F, 1.0F });

    updateRecords(scene, lod);
    if (draws->recordRevisions[imageIndex] != draws->revision) {
        std::memcpy(draws->recordBuffers[imageIndex].getMappedData(),
          draws->records.data(),
          draws->records.size() * sizeof(CulledDraw));
        draws->recordRevisions[imageIndex] = draws->revision;
    }
    const vk::Extent2D extent = pyramid.depthExtent();
    const CullFrame view{ .view_proj = viewProjection,
        .planes = frustum.value_or(FrustumPlanes{}),
        .depth_size = { extent.width, extent.height },
        .levels = static_cast<uint32_t>(pyramid.levelExtents().size()),
        .draw_count = drawCount() };
    std::memcpy(frames[imageIndex].getMappedData(), &view, sizeof(view));
    writeSet(imageIndex);

    if (!draws->filled) {
        recordFill(commandBuffer);
        fillRecorded = true;
    }
    recordListsReused(commandBuffer);
    commandBuffer.fillBuffer(draws->counts.getBuffer(), 0, vk::WholeSize, 0);
    commandBuffer.fillBuffer(draws->tally.getBuffer(), 0, vk::WholeSize, 0);
    recordMemoryBarrier(commandBuffer, kTransfer, vk::AccessFlagBits2::eTransferWrite, kCompute, kStorageReadWrite);
    recordDispatch(commandBuffer, earlyPipeline, earlyLayout);
    recordMemoryBarrier(commandBuffer, kCompute, kStorageWrite, kIndirect, vk::AccessFlagBits2::eIndirectCommandRead);
    return true;
}

auto Kataglyphis::VulkanRendererInternals::OcclusionCuller::cullAgainst(vk::CommandBuffer commandBuffer,
  vk::Image depth,
  vk::ImageView depthView,
  vk::ImageAspectFlags depthAspect,
  vk::SampleCountFlagBits samples) -> DrawList
{
    const bool second_pass = std::exchange(passCulled, true);
    debug::ScopedCmdLabel const label(commandBuffer, "occlusion cull", { 0.35F, 0.55F, 0.35F, 1.0F });
    const vk::PipelineStageFlags2 depth_tests =
      vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(depth,
        vk::ImageLayout::eDepthStencilAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        depth_tests,
        vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        kCompute,
        vk::AccessFlagBits2::eShaderSampledRead,
        depthAspect));
    pyramid.recordBuild(commandBuffer, frameImage, depthView, samples);

    recordListsReused(commandBuffer);
    recordDispatch(commandBuffer, second_pass ? restPipeline : latePipeline, second_pass ? restLayout : lateLayout);
    recordMemoryBarrier(commandBuffer,
      kCompute,
      kStorageWrite,
      kIndirect | kTransfer,
      vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eTransferRead);

    const VulkanBuffer &readback = readbacks[frameImage];
    const vk::BufferCopy region{ 0, 0, kTallyBytes };
    commandBuffer.copyBuffer(draws->tally.getBuffer(), readback.getBuffer(), 1, &region);
    recordBufferBarrier(commandBuffer,
      buildBufferMemoryBarrier(readback.getBuffer(),
        kTransfer,
        vk::AccessFlagBits2::eTransferWrite,
        vk::PipelineStageFlagBits2::eHost,
        vk::AccessFlagBits2::eHostRead));
    countsRecorded = true;

    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(depth,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eDepthStencilAttachmentOptimal,
        kCompute,
        vk::AccessFlagBits2::eNone,
        depth_tests,
        vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        depthAspect));
    return second_pass ? DrawList::Rest : DrawList::Late;
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::recordIndirectCall(vk::CommandBuffer commandBuffer,
  DrawList list,
  const Step &step) const
{
    const auto list_index = static_cast<vk::DeviceSize>(list);
    const vk::Buffer arguments = draws->arguments.getBuffer();
    const vk::DeviceSize offset = (list_index * draws->records.size() + step.first) * kArgumentsStride;
    const auto stride = static_cast<uint32_t>(kArgumentsStride);
    if (device->indirectDraws() == IndirectDraws::Counted) {
        const vk::DeviceSize count_offset = (vk::DeviceSize{ step.run } * kDrawLists + list_index) * sizeof(uint32_t);
        commandBuffer.drawIndexedIndirectCount(
          arguments, offset, draws->counts.getBuffer(), count_offset, step.count, stride);
    } else {
        commandBuffer.drawIndexedIndirect(arguments, offset, step.count, stride);
    }
}

auto Kataglyphis::VulkanRendererInternals::OcclusionCuller::recordDraws(vk::CommandBuffer commandBuffer,
  DrawList list,
  const CulledPass &pass,
  Scene &scene,
  const std::optional<FrustumPlanes> &frustum,
  const std::optional<LodView> &lod,
  PushConstantRasterizer &pushConstant,
  bool withGlass) const -> MeshDrawStats
{
    MeshDrawStats stats{ 0, 0, 0, 0 };
    for (const SceneMesh &mesh : draws->meshes) { stats.considered += mesh.places; }
    PushConstantRasterizer shared = pushConstant;
    shared.draws =
      device->getBufferDeviceAddress(vk::BufferDeviceAddressInfo{ draws->recordBuffers[frameImage].getBuffer() });
    bool indirect_bound = false;
    for (const Step &step : draws->steps) {
        if (step.gpuDriven) {
            if (!indirect_bound) {
                commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pass.indirect);
                commandBuffer.pushConstants(pass.layout, pass.pushConstantStages, 0, sizeof(shared), &shared);
                const vk::Buffer vertices = draws->vertices.getBuffer();
                const vk::DeviceSize start = 0;
                commandBuffer.bindVertexBuffers(0, 1, &vertices, &start);
                commandBuffer.bindIndexBuffer(draws->indices.getBuffer(), 0, vk::IndexType::eUint32);
                indirect_bound = true;
            }
            setMeshCulling(commandBuffer, step.culling);
            recordIndirectCall(commandBuffer, list, step);
            ++stats.calls;
            continue;
        }
        if (list == DrawList::Late || list == DrawList::Rest) { continue; }
        const SceneMesh &place = draws->meshes[step.first];
        if (place.glass && !withGlass) { continue; }
        Mesh *const mesh = scene.findMesh(place.model, place.mesh);
        if (mesh == nullptr) { continue; }
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pass.direct);
        recordMeshDraws(commandBuffer,
          pass.layout,
          pass.pushConstantStages,
          *mesh,
          scene.getModelMatrix(place.model),
          step.first,
          frustum,
          lod,
          pushConstant,
          stats);
        indirect_bound = false;
    }
    return stats;
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::frameSubmitted()
{
    if (fillRecorded && draws) { draws->filled = true; }
    if (countsRecorded) { countsWritten[frameImage] = true; }
    frameDropped();
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::frameDropped()
{
    fillRecorded = false;
    countsRecorded = false;
}

auto Kataglyphis::VulkanRendererInternals::OcclusionCuller::readCounts(uint32_t imageIndex) const
  -> std::optional<CullCounts>
{
    if (imageIndex >= countsWritten.size() || !countsWritten[imageIndex]) { return std::nullopt; }
    CullCounts counts{};
    std::memcpy(&counts, readbacks[imageIndex].getMappedData(), sizeof(counts));
    return counts;
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::forgetCounts(uint32_t imageIndex)
{
    if (imageIndex < countsWritten.size()) { countsWritten[imageIndex] = false; }
}

vk::DeviceSize Kataglyphis::VulkanRendererInternals::OcclusionCuller::targetBytes() const
{
    if (!active()) { return 0; }
    vk::DeviceSize bytes = pyramid.pictureBytes() + kTallyBytes + draws->geometryBytes;
    const vk::DeviceSize records = draws->records.size();
    bytes += records * (sizeof(uint32_t) + kDrawLists * kArgumentsStride + imageCount() * sizeof(CulledDraw));
    return bytes + vk::DeviceSize{ kDrawLists } * draws->runs * sizeof(uint32_t);
}

void Kataglyphis::VulkanRendererInternals::OcclusionCuller::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    destroyPipelines();
    draws.reset();
    pyramid.cleanUp();
    descriptors.cleanUp();
    frames.clear();
    readbacks.clear();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::OcclusionCuller::~OcclusionCuller() { cleanUp(); }
