module;
#include "common/ImageBarrierHelper.hpp"
#include "common/Utilities.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/accelerationStructures/BlasCompaction.hpp"
#include "renderer/accelerationStructures/BlasGeometryLimits.hpp"
#include "renderer/accelerationStructures/BlasReuse.hpp"
#include "renderer/accelerationStructures/BottomLevelAccelerationStructure.hpp"
#include "renderer/accelerationStructures/TlasInstance.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <spdlog/spdlog.h>
#include <tuple>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.as_manager;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.object_description;

namespace {
// An update must name the flags the build did, and only a build with eAllowUpdate can be updated.
constexpr vk::BuildAccelerationStructureFlagsKHR kTlasBuildFlags =
  vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace | vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate;
}// namespace

Kataglyphis::VulkanRendererInternals::ASManager::ASManager() = default;

void Kataglyphis::VulkanRendererInternals::ASManager::createASForScene(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  Kataglyphis::Scene *scene)
{
    this->vulkanDevice = device;
    buildPool = commandPool;
    if (scene == nullptr || scene->getModelCount() == 0 || !ensureBuildTimeline()) { return; }
    // An addModel or a finished async load appends, so only the new model builds; a reload replaces model 0.
    const std::size_t kept = Kataglyphis::reusableBlasPrefix(blasModels, scene->get_model_list());
    destroyBLASFrom(kept);
    BuildBatch batch;
    if (!beginBatch(batch)) {
        spdlog::error("ASManager::createASForScene: no command buffer; ray and path tracing keep the previous TLAS.");
        return;
    }
    if (!createBLAS(device, batch, scene)) {
        discardBatch(batch);
        spdlog::error(
          "ASManager::createASForScene: BLAS build failed; no acceleration structure this scene change; ray "
          "tracing and path tracing will keep the previous TLAS.");
        return;
    }
    const bool top_level_recorded = createTLAS(device, batch, scene);
    if (submitBatch(batch) == 0) {
        // Nothing ran, so the structures it recorded were never built.
        discardBatch(batch);
        destroyBLASFrom(kept);
        if (top_level_recorded) { releaseTLAS(); }
        spdlog::error("ASManager::createASForScene: the build's submit failed; ray and path tracing are off.");
        return;
    }
    blasBuildCount += blas.size() - kept;
    if (top_level_recorded) { ++tlasBuildCount; }
}

bool Kataglyphis::VulkanRendererInternals::ASManager::createBLAS(const std::shared_ptr<VulkanDevice> &device,
  BuildBatch &batch,
  Kataglyphis::Scene *scene)
{
    const std::size_t first = blas.size();
    if (first >= scene->getModelCount()) { return true; }
    const std::size_t new_count = scene->getModelCount() - first;

    std::vector<BlasInput> blas_input(new_count);

    for (std::size_t input_index = 0; input_index < new_count; input_index++) {
        std::shared_ptr<Model> const mesh_model = scene->get_model_list()[first + input_index];
        batch.models.push_back(mesh_model);
        blas_input[input_index].as_geometry.reserve(mesh_model->getMeshCount());
        blas_input[input_index].as_build_offset_info.reserve(mesh_model->getMeshCount());

        for (size_t mesh_index = 0; mesh_index < mesh_model->getMeshCount(); mesh_index++) {
            vk::AccelerationStructureGeometryKHR acceleration_structure_geometry{};
            vk::AccelerationStructureBuildRangeInfoKHR acceleration_structure_build_range_info{};

            objectToVkGeometryKHR(device,
              mesh_model->getMesh(mesh_index),
              acceleration_structure_geometry,
              acceleration_structure_build_range_info);

            blas_input[input_index].as_geometry.push_back(acceleration_structure_geometry);
            blas_input[input_index].as_build_offset_info.push_back(acceleration_structure_build_range_info);
        }
    }

    std::vector<BuildAccelerationStructure> build_as_structures;
    build_as_structures.resize(new_count);

    vk::DeviceSize max_scratch_size = 0;

    for (std::size_t i = 0; i < new_count; i++) {
        vk::DeviceSize current_scratch_size = 0;
        vk::DeviceSize current_size = 0;

        createAccelerationStructureInfosBLAS(
          device, build_as_structures[i], blas_input[i], current_scratch_size, current_size);

        max_scratch_size = std::max(max_scratch_size, current_scratch_size);
    }

    VulkanBuffer &scratchBuffer = batch.transient.emplace_back();

    scratchBuffer.create(device,
      "blas build scratch",
      max_scratch_size,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
        | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);

    vk::BufferDeviceAddressInfo scratch_buffer_device_address_info{};
    scratch_buffer_device_address_info.buffer = scratchBuffer.getBuffer();

    vk::DeviceAddress const scratch_buffer_address =
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(device->getLogicalDevice()),
        reinterpret_cast<VkBufferDeviceAddressInfo *>(&scratch_buffer_device_address_info));

    // Read once this batch's submit is done, so compaction needs no wait.
    vk::QueryPoolCreateInfo query_pool_create_info{};
    query_pool_create_info.queryType = vk::QueryType::eAccelerationStructureCompactedSizeKHR;
    query_pool_create_info.queryCount = static_cast<uint32_t>(new_count);
    const vk::Device logical = device->getLogicalDevice();
    batch.compactionSizes =
      vkCheck(logical.createQueryPool(query_pool_create_info), "Failed to create query pool for BLAS compaction!");
    debug::nameObject(logical, batch.compactionSizes, "blas compaction sizes");
    batch.compactionFirst = first;
    batch.commands.resetQueryPool(batch.compactionSizes, 0, static_cast<uint32_t>(new_count));

    for (std::size_t i = 0; i < new_count; i++) {
        createSingleBlas(device, batch.commands, build_as_structures[i], scratch_buffer_address, first + i);

        // The next model's build writes the same scratch buffer, so a read-only dst scope left a WAW (sync validation).
        Kataglyphis::recordMemoryBarrier(batch.commands,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
        batch.compactionHandles.push_back(build_as_structures[i].single_blas.vulkanAS);
    }
    batch.commands.writeAccelerationStructuresPropertiesKHR(static_cast<uint32_t>(new_count),
      batch.compactionHandles.data(),
      vk::QueryType::eAccelerationStructureCompactedSizeKHR,
      batch.compactionSizes,
      0);

    for (std::size_t i = 0; i < new_count; i++) {
        blas.emplace_back(std::move(build_as_structures[i].single_blas));
        blasModels.emplace_back(scene->get_model_list()[first + i]);
    }
    return true;
}

void Kataglyphis::VulkanRendererInternals::ASManager::destroyBLASFrom(std::size_t first)
{
    // Frames in flight may still trace them.
    for (std::size_t i = first; i < blas.size(); i++) {
        retired.add(blas[i].vulkanAS, std::move(blas[i].vulkanBuffer));
        blas[i].vulkanAS = nullptr;
    }
    if (first < blas.size()) { blas.resize(first); }
    if (first < blasModels.size()) { blasModels.resize(first); }
    // A later BLAS may reuse a destroyed handle, so a pending compaction must not mistake it for the one it queried.
    const auto overlaps = [first](const PendingCompaction &pending) {
        return pending.first + pending.handles.size() > first;
    };
    for (const PendingCompaction &pending : pendingCompactions) {
        if (!overlaps(pending)) { continue; }
        // Its build may still be writing the query.
        buildRetireQueue.retire(lastBuildValue,
          [logical = vulkanDevice->getLogicalDevice(), pool = pending.sizes] { logical.destroyQueryPool(pool); });
    }
    std::erase_if(pendingCompactions, overlaps);
}

auto Kataglyphis::VulkanRendererInternals::ASManager::getBlasHandles() const
  -> std::vector<vk::AccelerationStructureKHR>
{
    std::vector<vk::AccelerationStructureKHR> handles;
    handles.reserve(blas.size());
    for (auto const &entry : blas) { handles.push_back(entry.vulkanAS); }
    return handles;
}

void Kataglyphis::VulkanRendererInternals::ASManager::collect(Kataglyphis::Scene *scene)
{
    if (!vulkanDevice || !buildTimeline) { return; }
    const std::uint64_t done = completedBuildValue();
    std::ignore = buildRetireQueue.releaseCompleted(done);
    while (!pendingCompactions.empty() && pendingCompactions.front().built <= done) {
        PendingCompaction pending = std::move(pendingCompactions.front());
        pendingCompactions.pop_front();
        compactBLAS(scene, std::move(pending));
    }
}

namespace Kataglyphis::VulkanRendererInternals {
namespace {
    vk::Result readCompactedSizes(vk::Device logical, vk::QueryPool sizes, std::vector<vk::DeviceSize> &compacted_sizes)
    {
        return logical.getQueryPoolResults(sizes,
          0,
          static_cast<uint32_t>(compacted_sizes.size()),
          compacted_sizes.size() * sizeof(vk::DeviceSize),
          compacted_sizes.data(),
          sizeof(vk::DeviceSize),
          vk::QueryResultFlagBits::e64);
    }

    // Records the copies into commands; they run when the batch is submitted.
    vk::DeviceSize recordCompactingCopies(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandBuffer commands,
      const std::vector<BottomLevelAccelerationStructure> &blas,
      std::size_t first,
      const std::vector<vk::DeviceSize> &compacted_sizes,
      std::vector<BottomLevelAccelerationStructure> &swapped)
    {
        const vk::Device logical = device->getLogicalDevice();
        vk::DeviceSize total_compacted = 0;
        for (std::size_t i = 0; i < swapped.size(); ++i) {
            total_compacted += compacted_sizes[i];

            swapped[i].vulkanBuffer.create(device,
              debug::ObjectName("blas", first + i),
              compacted_sizes[i],
              vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress
                | vk::BufferUsageFlagBits::eTransferDst,
              vk::MemoryPropertyFlagBits::eDeviceLocal,
              vk::MemoryAllocateFlagBits::eDeviceAddress);

            vk::AccelerationStructureCreateInfoKHR create_info{};
            create_info.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
            create_info.size = compacted_sizes[i];
            create_info.buffer = swapped[i].vulkanBuffer.getBuffer();
            swapped[i].vulkanAS = vkCheck(logical.createAccelerationStructureKHR(create_info),
              "Failed to create compacted acceleration structure!");
            debug::nameObject(logical, swapped[i].vulkanAS, debug::ObjectName("blas", first + i));

            vk::CopyAccelerationStructureInfoKHR copy_info{};
            copy_info.src = blas[first + i].vulkanAS;
            copy_info.dst = swapped[i].vulkanAS;
            copy_info.mode = vk::CopyAccelerationStructureModeKHR::eCompact;
            commands.copyAccelerationStructureKHR(copy_info);
        }
        return total_compacted;
    }

    // Swaps each entry of swapped into its BLAS slot and repoints the TLAS; a second call restores the slots.
    void swapBlasSlots(std::vector<BottomLevelAccelerationStructure> &blas,
      std::vector<vk::AccelerationStructureKHR> &tlasBlas,
      std::size_t first,
      std::vector<BottomLevelAccelerationStructure> &swapped)
    {
        for (std::size_t i = 0; i < swapped.size(); ++i) {
            std::swap(blas[first + i], swapped[i]);
            tlasBlas[first + i] = blas[first + i].vulkanAS;
        }
    }

    void destroyCopies(vk::Device logical, const std::vector<BottomLevelAccelerationStructure> &swapped)
    {
        for (const BottomLevelAccelerationStructure &copy : swapped) {
            logical.destroyAccelerationStructureKHR(copy.vulkanAS);
        }
    }

    // Frames submitted before the copies may still trace the originals, so the queue frees them at the build's serial.
    void retireOriginals(FrameRetireQueue &queue,
      std::uint64_t submitted,
      vk::Device logical,
      std::vector<BottomLevelAccelerationStructure> &swapped)
    {
        auto originals = std::make_shared<ASManager::Retired>();
        for (BottomLevelAccelerationStructure &original : swapped) {
            originals->add(original.vulkanAS, std::move(original.vulkanBuffer));
        }
        queue.retire(submitted, [logical, originals] { originals->release(logical); });
    }
}// namespace
}// namespace Kataglyphis::VulkanRendererInternals

void Kataglyphis::VulkanRendererInternals::ASManager::compactBLAS(Kataglyphis::Scene *scene,
  PendingCompaction &&pending)
{
    const vk::Device logical = vulkanDevice->getLogicalDevice();
    const std::size_t first = pending.first;
    const std::size_t count = pending.handles.size();
    // The build is done, so the pool is idle and every way out may destroy it.
    const auto drop_pool = [&] { logical.destroyQueryPool(pending.sizes); };

    // The TLAS traces the originals, so compaction needs the update that points it at the copies.
    bool applies =
      count > 0 && first + count <= blas.size() && first + count <= tlasBlas.size() && canUpdateTLAS(scene);
    for (std::size_t i = 0; applies && i < count; ++i) { applies = blas[first + i].vulkanAS == pending.handles[i]; }
    if (!applies) {
        drop_pool();
        return;
    }

    std::vector<vk::DeviceSize> compacted_sizes(count);
    // No eWait: the timeline says the build, and with it the query, is done.
    vk::Result const query_result = readCompactedSizes(logical, pending.sizes, compacted_sizes);
    drop_pool();
    if (query_result != vk::Result::eSuccess) {
        spdlog::warn(
          "ASManager: compacted-size query failed ({}); keeping uncompacted BLAS.", static_cast<int>(query_result));
        return;
    }
    if (!Kataglyphis::compactedSizesAreUsable(compacted_sizes)) {
        spdlog::warn("ASManager: driver reported an empty or 0-byte compacted BLAS size; keeping uncompacted BLAS.");
        return;
    }

    BuildBatch batch;
    if (!beginBatch(batch)) {
        spdlog::error("ASManager::compactBLAS: no command buffer; keeping uncompacted BLAS.");
        return;
    }
    std::vector<BottomLevelAccelerationStructure> swapped(count);
    const vk::DeviceSize total_compacted =
      recordCompactingCopies(vulkanDevice, batch.commands, blas, first, compacted_sizes, swapped);
    // The update reads the instances' new addresses, so the copies take their slots first; swapped holds the originals.
    swapBlasSlots(blas, tlasBlas, first, swapped);
    // Its first barrier orders the update after the copies, which write at the build stage.
    recordInstanceUpdate(batch.commands, scene);
    const std::uint64_t submitted = submitBatch(batch);
    if (submitted == 0) {
        discardBatch(batch);
        swapBlasSlots(blas, tlasBlas, first, swapped);
        destroyCopies(logical, swapped);
        spdlog::error("ASManager::compactBLAS: the copies' submit failed; keeping uncompacted BLAS.");
        return;
    }
    // Frames before the copies trace the originals, and the copies read them.
    retireOriginals(buildRetireQueue, submitted, logical, swapped);
    ++blasCompactionCount;
    spdlog::info("ASManager: compacted {} BLAS, {} bytes total after compaction.", count, total_compacted);
}

bool Kataglyphis::VulkanRendererInternals::ASManager::createTLAS(const std::shared_ptr<VulkanDevice> &device,
  BuildBatch &batch,
  Kataglyphis::Scene *scene)
{
    if (blas.size() < scene->getModelCount()) {
        spdlog::error(
          "ASManager::createTLAS: fewer BLAS ({}) than models ({}); a prior BLAS build failed, skipping TLAS "
          "build and keeping the previous TLAS.",
          blas.size(),
          scene->getModelCount());
        return false;
    }

    // instanceCustomIndex is the flat index of the model's first mesh, not model_index; shaders add GeometryIndex().
    const std::vector<uint32_t> mesh_base_offsets = Kataglyphis::meshBaseOffsets(scene->getMeshCountPerModel());
    if (!Kataglyphis::meshBasesFitInstanceCustomIndex(mesh_base_offsets)) {
        spdlog::error(
          "ASManager::createTLAS: the last model's first mesh ({}) is past instanceCustomIndex's 24 bits, skipping "
          "TLAS build and keeping the previous TLAS.",
          mesh_base_offsets.back());
        return false;
    }

    const std::vector<vk::AccelerationStructureInstanceKHR> tlas_instances =
      tlasInstances(*device, *scene, mesh_base_offsets);
    const vk::DeviceSize instance_bytes = tlas_instances.size() * sizeof(vk::AccelerationStructureInstanceKHR);

    VulkanBuffer &instanceStaging = batch.transient.emplace_back();
    instanceStaging.create(device,
      "tlas instance staging",
      instance_bytes,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    if (instanceStaging.getMappedData() == nullptr) {
        spdlog::error("ASManager::createTLAS: the instance staging buffer is not mapped, keeping the previous TLAS.");
        return false;
    }
    std::memcpy(instanceStaging.getMappedData(), tlas_instances.data(), instance_bytes);

    releaseTLAS();

    VulkanBuffer &geometryInstanceBuffer = tlas.instanceBuffer;
    geometryInstanceBuffer.create(device,
      "tlas instances",
      instance_bytes,
      vk::BufferUsageFlagBits::eShaderDeviceAddress
        | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);
    const vk::BufferCopy instance_copy{ 0, 0, instance_bytes };
    batch.commands.copyBuffer(instanceStaging.getBuffer(), geometryInstanceBuffer.getBuffer(), 1, &instance_copy);

    vk::BufferDeviceAddressInfo geometry_instance_buffer_device_address_info{};
    geometry_instance_buffer_device_address_info.buffer = geometryInstanceBuffer.getBuffer();

    vk::DeviceAddress const geometry_instance_buffer_address =
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(device->getLogicalDevice()),
        reinterpret_cast<VkBufferDeviceAddressInfo *>(&geometry_instance_buffer_device_address_info));

    // The build reads its instance buffer as a shader read (vkCmdBuildAccelerationStructuresKHR's input-buffer rule).
    Kataglyphis::recordMemoryBarrier(batch.commands,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eShaderRead);

    vk::AccelerationStructureGeometryInstancesDataKHR acceleration_structure_geometry_instances_data{};
    acceleration_structure_geometry_instances_data.data.deviceAddress = geometry_instance_buffer_address;

    vk::AccelerationStructureGeometryKHR topAS_acceleration_structure_geometry{};
    topAS_acceleration_structure_geometry.geometryType = vk::GeometryTypeKHR::eInstances;
    topAS_acceleration_structure_geometry.geometry.instances = acceleration_structure_geometry_instances_data;

    vk::AccelerationStructureBuildGeometryInfoKHR acceleration_structure_build_geometry_info{};
    acceleration_structure_build_geometry_info.type = vk::AccelerationStructureTypeKHR::eTopLevel;
    acceleration_structure_build_geometry_info.flags = kTlasBuildFlags;
    acceleration_structure_build_geometry_info.mode = vk::BuildAccelerationStructureModeKHR::eBuild;
    acceleration_structure_build_geometry_info.srcAccelerationStructure = nullptr;
    acceleration_structure_build_geometry_info.geometryCount = 1;
    acceleration_structure_build_geometry_info.pGeometries = &topAS_acceleration_structure_geometry;

    vk::AccelerationStructureBuildSizesInfoKHR acceleration_structure_build_sizes_info{};

    auto const count_instance = static_cast<uint32_t>(tlas_instances.size());
    device->getLogicalDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice,
      &acceleration_structure_build_geometry_info,
      &count_instance,
      &acceleration_structure_build_sizes_info);

    VulkanBuffer &tlasVulkanBuffer = tlas.vulkanBuffer;
    tlasVulkanBuffer.create(device,
      "tlas",
      acceleration_structure_build_sizes_info.accelerationStructureSize,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress
        | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);

    vk::AccelerationStructureCreateInfoKHR acceleration_structure_create_info{};
    acceleration_structure_create_info.createFlags = {};
    acceleration_structure_create_info.buffer = tlasVulkanBuffer.getBuffer();
    acceleration_structure_create_info.offset = 0;
    acceleration_structure_create_info.size = acceleration_structure_build_sizes_info.accelerationStructureSize;
    acceleration_structure_create_info.type = vk::AccelerationStructureTypeKHR::eTopLevel;
    acceleration_structure_create_info.deviceAddress = 0;

    vk::AccelerationStructureKHR &tlAS = tlas.vulkanAS;
    tlAS = vkCheck(device->getLogicalDevice().createAccelerationStructureKHR(acceleration_structure_create_info),
      "Failed to create top-level acceleration structure!");
    debug::nameObject(device->getLogicalDevice(), tlAS, "tlas");

    VulkanBuffer &scratchBuffer = batch.transient.emplace_back();

    scratchBuffer.create(device,
      "tlas build scratch",
      acceleration_structure_build_sizes_info.buildScratchSize,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
        | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);
    tlas.updateScratchBuffer.create(device,
      "tlas update scratch",
      std::max<vk::DeviceSize>(acceleration_structure_build_sizes_info.updateScratchSize, 1),
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);

    vk::BufferDeviceAddressInfo scratch_buffer_device_address_info{};
    scratch_buffer_device_address_info.buffer = scratchBuffer.getBuffer();

    vk::DeviceAddress const scratch_buffer_address =
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(device->getLogicalDevice()),
        reinterpret_cast<VkBufferDeviceAddressInfo *>(&scratch_buffer_device_address_info));

    acceleration_structure_build_geometry_info.scratchData.deviceAddress = scratch_buffer_address;
    acceleration_structure_build_geometry_info.srcAccelerationStructure = nullptr;
    acceleration_structure_build_geometry_info.dstAccelerationStructure = tlAS;

    vk::AccelerationStructureBuildRangeInfoKHR acceleration_structure_build_range_info{};
    acceleration_structure_build_range_info.primitiveCount = scene->getModelCount();
    acceleration_structure_build_range_info.primitiveOffset = 0;
    acceleration_structure_build_range_info.firstVertex = 0;
    acceleration_structure_build_range_info.transformOffset = 0;

    vk::AccelerationStructureBuildRangeInfoKHR const *acceleration_structure_build_range_infos =
      &acceleration_structure_build_range_info;

    // A BLAS built in this batch is ordered before this read by the barrier after its build.
    batch.commands.buildAccelerationStructuresKHR(
      1, &acceleration_structure_build_geometry_info, &acceleration_structure_build_range_infos);

    tlasModels.assign(scene->get_model_list().begin(), scene->get_model_list().end());
    tlasBlas.clear();
    for (std::size_t model_index = 0; model_index < scene->getModelCount(); ++model_index) {
        tlasBlas.push_back(blas[model_index].vulkanAS);
    }
    return true;
}

void Kataglyphis::VulkanRendererInternals::ASManager::createTLAS(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  Kataglyphis::Scene *scene)
{
    this->vulkanDevice = device;
    buildPool = commandPool;
    if (scene == nullptr || !ensureBuildTimeline()) { return; }
    BuildBatch batch;
    if (!beginBatch(batch)) {
        spdlog::error("ASManager::createTLAS: failed to begin command buffer, skipping TLAS build.");
        return;
    }
    if (!createTLAS(device, batch, scene)) {
        discardBatch(batch);
        return;
    }
    if (submitBatch(batch) == 0) {
        discardBatch(batch);
        // The handle exists but was never built, and the next traced frame would read it.
        releaseTLAS();
        spdlog::error("ASManager::createTLAS: failed to submit TLAS build commands; ray and path tracing are off.");
        return;
    }
    ++tlasBuildCount;
}

bool Kataglyphis::VulkanRendererInternals::ASManager::ensureBuildTimeline()
{
    if (buildTimeline) { return true; }
    vk::SemaphoreTypeCreateInfo type_info{ vk::SemaphoreType::eTimeline, lastBuildValue };
    vk::SemaphoreCreateInfo create_info{};
    create_info.pNext = &type_info;
    const vk::Device logical = vulkanDevice->getLogicalDevice();
    auto [result, semaphore] = logical.createSemaphore(create_info);
    if (result != vk::Result::eSuccess) {
        spdlog::error("ASManager: no build timeline (vk::Result={}); nothing is built.", static_cast<int>(result));
        return false;
    }
    buildTimeline = semaphore;
    debug::nameObject(logical, buildTimeline, "acceleration structure builds");
    return true;
}

bool Kataglyphis::VulkanRendererInternals::ASManager::beginBatch(BuildBatch &batch) const
{
    const vk::Device logical = vulkanDevice->getLogicalDevice();
    vk::CommandBufferAllocateInfo alloc_info{ buildPool, vk::CommandBufferLevel::ePrimary, 1 };
    std::array<vk::CommandBuffer, 1> buffers{};
    if (!buildPool || logical.allocateCommandBuffers(&alloc_info, buffers.data()) != vk::Result::eSuccess) {
        return false;
    }
    debug::nameObject(logical, buffers[0], "acceleration structure build");
    const vk::CommandBufferBeginInfo begin_info{ vk::CommandBufferUsageFlagBits::eOneTimeSubmit };
    if (buffers[0].begin(&begin_info) != vk::Result::eSuccess) {
        logical.freeCommandBuffers(buildPool, buffers[0]);
        return false;
    }
    batch.commands = buffers[0];
    return true;
}

void Kataglyphis::VulkanRendererInternals::ASManager::discardBatch(BuildBatch &batch) const
{
    const vk::Device logical = vulkanDevice->getLogicalDevice();
    if (batch.commands) { logical.freeCommandBuffers(buildPool, batch.commands); }
    if (batch.compactionSizes) { logical.destroyQueryPool(batch.compactionSizes); }
    batch = BuildBatch{};
}

auto Kataglyphis::VulkanRendererInternals::ASManager::submitBatch(BuildBatch &batch) -> std::uint64_t
{
    // Later submits on the queue trace, update and copy what this batch built, and a frame in flight is one of them.
    Kataglyphis::recordMemoryBarrier(batch.commands,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eAccelerationStructureWriteKHR | vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eRayTracingShaderKHR | vk::PipelineStageFlagBits2::eComputeShader
        | vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR
        | vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferWrite);
    // Under VULKAN_HPP_NO_EXCEPTIONS vk::CommandBuffer::end() asserts on a failure instead of returning it.
    if (static_cast<vk::Result>(
          VULKAN_HPP_DEFAULT_DISPATCHER.vkEndCommandBuffer(static_cast<VkCommandBuffer>(batch.commands)))
        != vk::Result::eSuccess) {
        spdlog::error("ASManager: a build's commands did not end.");
        return 0;
    }
    const std::uint64_t value = lastBuildValue + 1;
    const vk::SemaphoreSubmitInfo signal{ buildTimeline, value, vk::PipelineStageFlagBits2::eAllCommands };
    const vk::SemaphoreSubmitInfo gate{ testGate, testGateValue, vk::PipelineStageFlagBits2::eAllCommands };
    const vk::CommandBufferSubmitInfo command_info{ batch.commands };
    vk::SubmitInfo2 submit_info{};
    submit_info.waitSemaphoreInfoCount = testGate ? 1U : 0U;
    submit_info.pWaitSemaphoreInfos = &gate;
    submit_info.commandBufferInfoCount = 1;
    submit_info.pCommandBufferInfos = &command_info;
    submit_info.signalSemaphoreInfoCount = 1;
    submit_info.pSignalSemaphoreInfos = &signal;
    // The count-and-pointer overload returns a failure; the enhanced one asserts on it without exceptions.
    const vk::Result result = vulkanDevice->getGraphicsQueue().submit2(1, &submit_info, vk::Fence{});
    if (result != vk::Result::eSuccess) {
        spdlog::error("ASManager: a build's submit failed (vk::Result={}).", static_cast<int>(result));
        return 0;
    }
    lastBuildValue = value;
    ++buildSubmits;
    if (batch.compactionSizes) {
        pendingCompactions.push_back(PendingCompaction{
          value, std::exchange(batch.compactionSizes, {}), batch.compactionFirst, std::move(batch.compactionHandles) });
    }
    auto held = std::make_shared<BuildBatch>(std::exchange(batch, {}));
    buildRetireQueue.retire(value, [logical = vulkanDevice->getLogicalDevice(), pool = buildPool, held] {
        logical.freeCommandBuffers(pool, held->commands);
        held->transient.clear();
        held->models.clear();
    });
    return value;
}

void Kataglyphis::VulkanRendererInternals::ASManager::waitForBuild(std::uint64_t value)
{
    ++hostWaits;
    const vk::SemaphoreWaitInfo wait_info{ {}, 1, &buildTimeline, &value };
    std::ignore = vulkanDevice->getLogicalDevice().waitSemaphores(&wait_info, UINT64_MAX);
}

bool Kataglyphis::VulkanRendererInternals::ASManager::buildsUnfinished() const
{ return vulkanDevice && buildTimeline && completedBuildValue() < lastBuildValue; }

auto Kataglyphis::VulkanRendererInternals::ASManager::completedBuildValue() const -> std::uint64_t
{
    std::uint64_t completed = 0;
    // A lost device runs nothing more, so everything submitted counts as done.
    if (vulkanDevice->getLogicalDevice().getSemaphoreCounterValue(buildTimeline, &completed) != vk::Result::eSuccess) {
        return lastBuildValue;
    }
    return completed;
}

auto Kataglyphis::VulkanRendererInternals::ASManager::tlasInstances(const VulkanDevice &device,
  const Kataglyphis::Scene &scene,
  const std::vector<uint32_t> &meshBaseOffsets) const -> std::vector<vk::AccelerationStructureInstanceKHR>
{
    std::vector<vk::AccelerationStructureInstanceKHR> instances;
    instances.reserve(scene.getModelCount());
    for (std::size_t model_index = 0; model_index < scene.getModelCount(); model_index++) {
        vk::AccelerationStructureDeviceAddressInfoKHR acceleration_structure_device_address_info{};
        acceleration_structure_device_address_info.accelerationStructure = blas[model_index].vulkanAS;

        vk::AccelerationStructureInstanceKHR geometry_instance{};
        geometry_instance.transform =
          Kataglyphis::tlasInstanceTransform(scene.getModelMatrix(static_cast<uint32_t>(model_index)));
        // The callers' guard keeps every base inside the mask; the mask tells the compiler the 24-bit field holds it.
        geometry_instance.instanceCustomIndex = meshBaseOffsets[model_index] & Kataglyphis::kMaxInstanceCustomIndex;
        geometry_instance.mask = 0xFF;
        geometry_instance.instanceShaderBindingTableRecordOffset = 0;
        geometry_instance.flags =
          static_cast<VkGeometryInstanceFlagsKHR>(vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable);
        geometry_instance.accelerationStructureReference =
          device.getLogicalDevice().getAccelerationStructureAddressKHR(acceleration_structure_device_address_info);
        instances.emplace_back(geometry_instance);
    }
    return instances;
}

bool Kataglyphis::VulkanRendererInternals::ASManager::canUpdateTLAS(const Kataglyphis::Scene *scene) const
{
    if (scene == nullptr || !tlas.vulkanAS || !tlas.instanceBuffer.getBuffer()
        || !tlas.updateScratchBuffer.getBuffer()) {
        return false;
    }
    const std::vector<std::shared_ptr<Model>> &models = scene->get_model_list();
    if (models.size() != tlasModels.size() || models.size() > blas.size()
        || models.size() * sizeof(vk::AccelerationStructureInstanceKHR) > Kataglyphis::kMaxInlineUpdateBytes) {
        return false;
    }
    for (std::size_t model_index = 0; model_index < models.size(); ++model_index) {
        if (tlasModels[model_index].lock() != models[model_index]) { return false; }
        if (blas[model_index].vulkanAS != tlasBlas[model_index]) { return false; }
    }
    return true;
}

bool Kataglyphis::VulkanRendererInternals::ASManager::recordTLASUpdate(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene *scene)
{
    if (!canUpdateTLAS(scene)) { return false; }
    recordInstanceUpdate(commandBuffer, scene);
    ++tlasUpdateCount;
    return true;
}

void Kataglyphis::VulkanRendererInternals::ASManager::recordInstanceUpdate(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene *scene)
{
    const std::vector<uint32_t> mesh_base_offsets = Kataglyphis::meshBaseOffsets(scene->getMeshCountPerModel());
    const std::vector<vk::AccelerationStructureInstanceKHR> instances =
      tlasInstances(*vulkanDevice, *scene, mesh_base_offsets);

    // The last build read the instances and wrote the TLAS, and the frames before this one traced it.
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eRayTracingShaderKHR
        | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      vk::PipelineStageFlagBits2::eTransfer | vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eAccelerationStructureReadKHR
        | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
    commandBuffer.updateBuffer(tlas.instanceBuffer.getBuffer(),
      0,
      instances.size() * sizeof(vk::AccelerationStructureInstanceKHR),
      instances.data());
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eShaderRead);

    vk::BufferDeviceAddressInfo instance_address_info{};
    instance_address_info.buffer = tlas.instanceBuffer.getBuffer();
    vk::BufferDeviceAddressInfo scratch_address_info{};
    scratch_address_info.buffer = tlas.updateScratchBuffer.getBuffer();
    const vk::Device logical = vulkanDevice->getLogicalDevice();

    // Assigned whole: the union's default member is the triangles' struct, whose sType the layer would read.
    vk::AccelerationStructureGeometryInstancesDataKHR instances_data{};
    instances_data.data.deviceAddress = logical.getBufferAddress(instance_address_info);
    vk::AccelerationStructureGeometryKHR geometry{};
    geometry.geometryType = vk::GeometryTypeKHR::eInstances;
    geometry.geometry.instances = instances_data;

    vk::AccelerationStructureBuildGeometryInfoKHR update_info{};
    update_info.type = vk::AccelerationStructureTypeKHR::eTopLevel;
    update_info.flags = kTlasBuildFlags;
    update_info.mode = vk::BuildAccelerationStructureModeKHR::eUpdate;
    update_info.srcAccelerationStructure = tlas.vulkanAS;
    update_info.dstAccelerationStructure = tlas.vulkanAS;
    update_info.geometryCount = 1;
    update_info.pGeometries = &geometry;
    update_info.scratchData.deviceAddress = logical.getBufferAddress(scratch_address_info);

    vk::AccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = static_cast<uint32_t>(instances.size());
    const vk::AccelerationStructureBuildRangeInfoKHR *ranges = &range;
    commandBuffer.buildAccelerationStructuresKHR(1, &update_info, &ranges);
    ++instanceRewrites;

    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      vk::PipelineStageFlagBits2::eRayTracingShaderKHR | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eAccelerationStructureReadKHR);
}

void Kataglyphis::VulkanRendererInternals::ASManager::releaseTLAS()
{
    // Frames in flight may still trace it, so it waits in `retired`; cleanUp releases it at once on an idle device.
    retired.add(tlas.vulkanAS, std::move(tlas.vulkanBuffer));
    tlas.vulkanAS = nullptr;
    retired.addBuffer(std::move(tlas.instanceBuffer));
    retired.addBuffer(std::move(tlas.updateScratchBuffer));
    tlasModels.clear();
    tlasBlas.clear();
}

void Kataglyphis::VulkanRendererInternals::ASManager::cleanUp()
{
    // Normal when nothing was built (model still parsing, or no ray tracing): only createASForScene sets the device.
    if (!vulkanDevice) { return; }
    const vk::Device logical = vulkanDevice->getLogicalDevice();

    // The renderer drains first, so only a teardown that skipped it waits here; on a lost device it returns at once.
    if (buildTimeline && buildsUnfinished()) { waitForBuild(lastBuildValue); }
    std::ignore = buildRetireQueue.releaseAll();
    for (const PendingCompaction &pending : pendingCompactions) { logical.destroyQueryPool(pending.sizes); }
    pendingCompactions.clear();
    if (buildTimeline) { logical.destroySemaphore(buildTimeline); }
    buildTimeline = nullptr;

    releaseTLAS();
    retired.release(logical);

    for (auto &bla : blas) {
        vulkanDevice->getLogicalDevice().destroyAccelerationStructureKHR(bla.vulkanAS);
        bla.vulkanAS = nullptr;

        bla.vulkanBuffer.cleanUp();
    }
    blas.clear();
    blasModels.clear();

    vulkanDevice.reset();
}

Kataglyphis::VulkanRendererInternals::ASManager::~ASManager() { cleanUp(); }

void Kataglyphis::VulkanRendererInternals::ASManager::createSingleBlas(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandBuffer command_buffer,
  BuildAccelerationStructure &build_as_structure,
  vk::DeviceAddress scratch_device_or_host_address,
  std::size_t index)
{
    vk::AccelerationStructureCreateInfoKHR acceleration_structure_create_info{};
    acceleration_structure_create_info.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
    acceleration_structure_create_info.size = build_as_structure.size_info.accelerationStructureSize;
    VulkanBuffer &blasVulkanBuffer = build_as_structure.single_blas.vulkanBuffer;
    blasVulkanBuffer.create(device,
      debug::ObjectName("blas", index),
      build_as_structure.size_info.accelerationStructureSize,
      vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress
        | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);

    acceleration_structure_create_info.buffer = blasVulkanBuffer.getBuffer();
    vk::AccelerationStructureKHR &blas_as = build_as_structure.single_blas.vulkanAS;
    blas_as = vkCheck(device->getLogicalDevice().createAccelerationStructureKHR(acceleration_structure_create_info),
      "Failed to create bottom-level acceleration structure!");
    debug::nameObject(device->getLogicalDevice(), blas_as, debug::ObjectName("blas", index));

    build_as_structure.build_info.dstAccelerationStructure = blas_as;
    build_as_structure.build_info.scratchData.deviceAddress = scratch_device_or_host_address;

    command_buffer.buildAccelerationStructuresKHR(1, &build_as_structure.build_info, &build_as_structure.range_info);
}

void Kataglyphis::VulkanRendererInternals::ASManager::createAccelerationStructureInfosBLAS(
  const std::shared_ptr<VulkanDevice> &device,
  BuildAccelerationStructure &build_as_structure,
  BlasInput &blas_input,
  vk::DeviceSize &current_scratch_size,
  vk::DeviceSize &current_size)
{
    build_as_structure.build_info.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
    // eAllowCompaction enables compactBLAS without slowing the trace.
    build_as_structure.build_info.flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace
                                          | vk::BuildAccelerationStructureFlagBitsKHR::eAllowCompaction;
    build_as_structure.build_info.mode = vk::BuildAccelerationStructureModeKHR::eBuild;
    build_as_structure.build_info.geometryCount = static_cast<uint32_t>(blas_input.as_geometry.size());
    build_as_structure.build_info.pGeometries = blas_input.as_geometry.data();

    build_as_structure.range_info = blas_input.as_build_offset_info.data();

    std::vector<uint32_t> max_primitive_cnt(blas_input.as_build_offset_info.size());

    for (uint32_t temp = 0; temp < static_cast<uint32_t>(blas_input.as_build_offset_info.size()); temp++) {
        max_primitive_cnt[temp] = blas_input.as_build_offset_info[temp].primitiveCount;
    }

    device->getLogicalDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice,
      &build_as_structure.build_info,
      max_primitive_cnt.data(),
      &build_as_structure.size_info);

    current_size = build_as_structure.size_info.accelerationStructureSize;
    current_scratch_size = build_as_structure.size_info.buildScratchSize;
}

void Kataglyphis::VulkanRendererInternals::ASManager::objectToVkGeometryKHR(const std::shared_ptr<VulkanDevice> &device,
  Kataglyphis::Mesh *mesh,
  vk::AccelerationStructureGeometryKHR &acceleration_structure_geometry,
  vk::AccelerationStructureBuildRangeInfoKHR &acceleration_structure_build_range_info)
{
    vk::BufferDeviceAddressInfo vertex_buffer_device_address_info{};
    vertex_buffer_device_address_info.buffer = mesh->getVertexBuffer();

    vk::BufferDeviceAddressInfo index_buffer_device_address_info{};
    index_buffer_device_address_info.buffer = mesh->getIndexBuffer();

    vk::DeviceAddress const vertex_buffer_address =
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(device->getLogicalDevice()),
        reinterpret_cast<VkBufferDeviceAddressInfo *>(&vertex_buffer_device_address_info));
    vk::DeviceAddress const index_buffer_address =
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(device->getLogicalDevice()),
        reinterpret_cast<VkBufferDeviceAddressInfo *>(&index_buffer_device_address_info));

    vk::DeviceOrHostAddressConstKHR vertex_device_or_host_address_const{};
    vertex_device_or_host_address_const.deviceAddress = vertex_buffer_address;

    vk::DeviceOrHostAddressConstKHR index_device_or_host_address_const{};
    index_device_or_host_address_const.deviceAddress = index_buffer_address;

    vk::AccelerationStructureGeometryTrianglesDataKHR acceleration_structure_triangles_data{};
    acceleration_structure_triangles_data.vertexFormat = vk::Format::eR32G32B32Sfloat;
    acceleration_structure_triangles_data.vertexData = vertex_device_or_host_address_const;
    acceleration_structure_triangles_data.vertexStride = sizeof(Vertex);
    const auto limits = Kataglyphis::blasTriangleLimits(mesh->getVertexCount(), mesh->getIndexCount());
    acceleration_structure_triangles_data.maxVertex = limits.maxVertex;
    acceleration_structure_triangles_data.indexType = vk::IndexType::eUint32;
    acceleration_structure_triangles_data.indexData = index_device_or_host_address_const;

    vk::AccelerationStructureGeometryDataKHR acceleration_structure_geometry_data{};
    acceleration_structure_geometry_data.triangles = acceleration_structure_triangles_data;

    acceleration_structure_geometry.geometryType = vk::GeometryTypeKHR::eTriangles;
    acceleration_structure_geometry.geometry = acceleration_structure_geometry_data;
    // eOpaque unless a MASK material needs raytrace.rahit.slang's any-hit alpha test.
    acceleration_structure_geometry.flags = Kataglyphis::blasGeometryFlags(mesh->hasMaskedMaterial());

    acceleration_structure_build_range_info.primitiveCount = limits.primitiveCount;
    acceleration_structure_build_range_info.primitiveOffset = 0;
    acceleration_structure_build_range_info.firstVertex = 0;
    acceleration_structure_build_range_info.transformOffset = 0;
}