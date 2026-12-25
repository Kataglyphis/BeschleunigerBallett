module;
#include "common/ImageBarrierHelper.hpp"
#include "common/Utilities.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/accelerationStructures/BlasCompaction.hpp"
#include "renderer/accelerationStructures/BlasGeometryLimits.hpp"
#include "renderer/accelerationStructures/BlasParts.hpp"
#include "renderer/accelerationStructures/BlasReuse.hpp"
#include "renderer/accelerationStructures/TlasInstance.hpp"
#include "scene/MeshInstances.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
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

// A posed mesh's BLAS is updated every traced pose instead of compacted once; neither flag slows the trace.
constexpr auto blasBuildFlags(bool posed) -> vk::BuildAccelerationStructureFlagsKHR
{
    return vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace
           | (posed ? vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate
                    : vk::BuildAccelerationStructureFlagBitsKHR::eAllowCompaction);
}

// One run of meshes shares its places, so the part's first mesh names them for all of it; none for one place.
auto placesOf(const Kataglyphis::Scene &scene, const Kataglyphis::BlasPart &part) -> std::span<const glm::mat4>
{
    const Kataglyphis::Mesh *mesh = scene.findMesh(part.model, part.firstMesh);
    return mesh != nullptr ? mesh->getInstances().places : std::span<const glm::mat4>{};
}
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
    const std::size_t kept_models = Kataglyphis::reusableBlasPrefix(blasModels, scene->get_model_list());
    destroyBLASFrom(kept_models);
    const std::size_t kept = blas.size();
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
        destroyBLASFrom(kept_models);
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
    const std::vector<BlasPart> parts = Kataglyphis::blasPartsOf(
      scene->getMeshCountPerModel(), scene->getPosedMeshCountPerModel(), scene->getStillMeshRunsPerModel());
    const std::size_t first = blas.size();
    if (first >= parts.size()) { return true; }
    const std::span<const BlasPart> new_parts = std::span(parts).subspan(first);
    const std::size_t new_count = new_parts.size();

    std::vector<BlasInput> blas_input(new_count);
    for (std::size_t i = 0; i < new_count; i++) {
        const std::shared_ptr<Model> &model = scene->get_model_list()[new_parts[i].model];
        batch.models.push_back(model);
        blas_input[i] = blasInputOf(device, *model, new_parts[i]);
    }

    std::vector<BuildAccelerationStructure> build_as_structures;
    build_as_structures.resize(new_count);

    vk::DeviceSize max_scratch_size = 0;

    for (std::size_t i = 0; i < new_count; i++) {
        vk::DeviceSize current_scratch_size = 0;
        vk::DeviceSize current_size = 0;

        createAccelerationStructureInfosBLAS(
          device, new_parts[i].posed, build_as_structures[i], blas_input[i], current_scratch_size, current_size);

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

    for (std::size_t i = 0; i < new_count; i++) {
        createSingleBlas(device, batch.commands, build_as_structures[i], scratch_buffer_address, first + i);

        // The next part's build writes the same scratch buffer, so a read-only dst scope left a WAW (sync validation).
        Kataglyphis::recordMemoryBarrier(batch.commands,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
        if (new_parts[i].posed) {
            build_as_structures[i].single_blas.updateScratchBuffer.create(device,
              debug::ObjectName("blas update scratch", first + i),
              std::max<vk::DeviceSize>(build_as_structures[i].size_info.updateScratchSize, 1),
              vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
              vk::MemoryPropertyFlagBits::eDeviceLocal,
              vk::MemoryAllocateFlagBits::eDeviceAddress);
        } else {
            batch.compactionSlots.push_back(first + i);
            batch.compactionHandles.push_back(build_as_structures[i].single_blas.vulkanAS);
        }
    }
    if (!batch.compactionHandles.empty()) {
        const auto still_count = static_cast<uint32_t>(batch.compactionHandles.size());
        // Read once this batch's submit is done, so compaction needs no wait.
        vk::QueryPoolCreateInfo query_pool_create_info{};
        query_pool_create_info.queryType = vk::QueryType::eAccelerationStructureCompactedSizeKHR;
        query_pool_create_info.queryCount = still_count;
        const vk::Device logical = device->getLogicalDevice();
        batch.compactionSizes =
          vkCheck(logical.createQueryPool(query_pool_create_info), "Failed to create query pool for BLAS compaction!");
        debug::nameObject(logical, batch.compactionSizes, "blas compaction sizes");
        batch.commands.resetQueryPool(batch.compactionSizes, 0, still_count);
        batch.commands.writeAccelerationStructuresPropertiesKHR(still_count,
          batch.compactionHandles.data(),
          vk::QueryType::eAccelerationStructureCompactedSizeKHR,
          batch.compactionSizes,
          0);
    }

    for (BuildAccelerationStructure &built : build_as_structures) { blas.emplace_back(std::move(built.single_blas)); }
    blasParts.assign(parts.begin(), parts.end());
    blasModels.assign(scene->get_model_list().begin(), scene->get_model_list().end());
    return true;
}

void Kataglyphis::VulkanRendererInternals::ASManager::destroyBLASFrom(std::size_t firstModel)
{
    const std::size_t first = Kataglyphis::blasPartsOfModels(blasParts, firstModel);
    // Frames in flight may still trace them.
    for (std::size_t i = first; i < blas.size(); i++) {
        retired.add(blas[i].vulkanAS, std::move(blas[i].vulkanBuffer));
        retired.addBuffer(std::move(blas[i].updateScratchBuffer));
        blas[i].vulkanAS = nullptr;
    }
    if (first < blas.size()) { blas.resize(first); }
    blasParts.resize(first);
    if (firstModel < blasModels.size()) { blasModels.resize(firstModel); }
    // A later BLAS may reuse a destroyed handle, so a pending compaction must not mistake it for the one it queried.
    const auto overlaps = [first](const PendingCompaction &pending) { return pending.slots.back() >= first; };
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
      const std::vector<std::size_t> &slots,
      const std::vector<vk::DeviceSize> &compacted_sizes,
      std::vector<BottomLevelAccelerationStructure> &swapped)
    {
        const vk::Device logical = device->getLogicalDevice();
        vk::DeviceSize total_compacted = 0;
        for (std::size_t i = 0; i < swapped.size(); ++i) {
            total_compacted += compacted_sizes[i];

            swapped[i].vulkanBuffer.create(device,
              debug::ObjectName("blas", slots[i]),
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
            debug::nameObject(logical, swapped[i].vulkanAS, debug::ObjectName("blas", slots[i]));

            vk::CopyAccelerationStructureInfoKHR copy_info{};
            copy_info.src = blas[slots[i]].vulkanAS;
            copy_info.dst = swapped[i].vulkanAS;
            copy_info.mode = vk::CopyAccelerationStructureModeKHR::eCompact;
            commands.copyAccelerationStructureKHR(copy_info);
        }
        return total_compacted;
    }

    // Swaps each entry of swapped into its BLAS slot and repoints the TLAS; a second call restores the slots.
    void swapBlasSlots(std::vector<BottomLevelAccelerationStructure> &blas,
      std::vector<vk::AccelerationStructureKHR> &tlasBlas,
      const std::vector<std::size_t> &slots,
      std::vector<BottomLevelAccelerationStructure> &swapped)
    {
        for (std::size_t i = 0; i < swapped.size(); ++i) {
            std::swap(blas[slots[i]], swapped[i]);
            tlasBlas[slots[i]] = blas[slots[i]].vulkanAS;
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
    const std::vector<std::size_t> &slots = pending.slots;
    const std::size_t count = slots.size();
    // The build is done, so the pool is idle and every way out may destroy it.
    const auto drop_pool = [&] { logical.destroyQueryPool(pending.sizes); };

    // The TLAS traces the originals, so compaction needs the update that points it at the copies.
    bool applies = count > 0 && slots.back() < std::min(blas.size(), tlasBlas.size()) && canUpdateTLAS(scene);
    for (std::size_t i = 0; applies && i < count; ++i) { applies = blas[slots[i]].vulkanAS == pending.handles[i]; }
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
      recordCompactingCopies(vulkanDevice, batch.commands, blas, slots, compacted_sizes, swapped);
    // The update reads the instances' new addresses, so the copies take their slots first; swapped holds the originals.
    swapBlasSlots(blas, tlasBlas, slots, swapped);
    // Its first barrier orders the update after the copies, which write at the build stage.
    recordInstanceUpdate(batch.commands, scene);
    const std::uint64_t submitted = submitBatch(batch);
    if (submitted == 0) {
        discardBatch(batch);
        swapBlasSlots(blas, tlasBlas, slots, swapped);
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
    // instanceCustomIndex is the flat index of the part's first mesh, not the part's own; shaders add GeometryIndex().
    const std::vector<uint32_t> part_mesh_bases = partMeshBases(*scene);
    if (blasModels.size() < scene->getModelCount() || blas.size() < part_mesh_bases.size()) {
        spdlog::error(
          "ASManager::createTLAS: {} of {} models have a BLAS; a prior BLAS build failed, skipping TLAS build and "
          "keeping the previous TLAS.",
          blasModels.size(),
          scene->getModelCount());
        return false;
    }
    if (!Kataglyphis::meshBasesFitInstanceCustomIndex(part_mesh_bases)) {
        spdlog::error(
          "ASManager::createTLAS: the last instance's first mesh ({}) is past instanceCustomIndex's 24 bits, skipping "
          "TLAS build and keeping the previous TLAS.",
          part_mesh_bases.back());
        return false;
    }

    const std::vector<vk::AccelerationStructureInstanceKHR> tlas_instances =
      tlasInstances(*device, *scene, part_mesh_bases);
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
    acceleration_structure_build_range_info.primitiveCount = count_instance;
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
    for (std::size_t i = 0; i < part_mesh_bases.size(); ++i) { tlasBlas.push_back(blas[i].vulkanAS); }
    tlasInstanceCount = tlas_instances.size();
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
        pendingCompactions.push_back(PendingCompaction{ value,
          std::exchange(batch.compactionSizes, {}),
          std::move(batch.compactionSlots),
          std::move(batch.compactionHandles) });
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

auto Kataglyphis::VulkanRendererInternals::ASManager::partMeshBases(const Kataglyphis::Scene &scene) const
  -> std::vector<uint32_t>
{
    const std::span<const BlasPart> parts =
      std::span(blasParts).first(Kataglyphis::blasPartsOfModels(blasParts, scene.getModelCount()));
    return Kataglyphis::blasPartMeshBases(parts, Kataglyphis::meshBaseOffsets(scene.getMeshCountPerModel()));
}

auto Kataglyphis::VulkanRendererInternals::ASManager::tlasInstances(const VulkanDevice &device,
  const Kataglyphis::Scene &scene,
  const std::vector<uint32_t> &partMeshBases) const -> std::vector<vk::AccelerationStructureInstanceKHR>
{
    std::vector<vk::AccelerationStructureInstanceKHR> instances;
    instances.reserve(partMeshBases.size());
    for (std::size_t i = 0; i < partMeshBases.size(); i++) {
        vk::AccelerationStructureDeviceAddressInfoKHR acceleration_structure_device_address_info{};
        acceleration_structure_device_address_info.accelerationStructure = blas[i].vulkanAS;

        vk::AccelerationStructureInstanceKHR geometry_instance{};
        // The callers' guard keeps every base inside the mask; the mask tells the compiler the 24-bit field holds it.
        geometry_instance.instanceCustomIndex = partMeshBases[i] & Kataglyphis::kMaxInstanceCustomIndex;
        geometry_instance.mask = 0xFF;
        geometry_instance.instanceShaderBindingTableRecordOffset = 0;
        geometry_instance.flags =
          static_cast<VkGeometryInstanceFlagsKHR>(vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable);
        geometry_instance.accelerationStructureReference =
          device.getLogicalDevice().getAccelerationStructureAddressKHR(acceleration_structure_device_address_info);
        const glm::mat4 model = scene.getModelMatrix(blasParts[i].model);
        const std::span<const glm::mat4> places = placesOf(scene, blasParts[i]);
        if (places.empty()) {
            geometry_instance.transform = Kataglyphis::tlasInstanceTransform(model);
            instances.emplace_back(geometry_instance);
        }
        for (const glm::mat4 &place : places) {
            geometry_instance.transform = Kataglyphis::tlasInstanceTransform(model * place);
            instances.emplace_back(geometry_instance);
        }
    }
    return instances;
}

auto Kataglyphis::VulkanRendererInternals::ASManager::firstInstances(const Kataglyphis::Scene *scene) const
  -> std::vector<uint32_t>
{
    if (!canUpdateTLAS(scene)) { return {}; }
    const std::span<const BlasPart> parts =
      std::span(blasParts).first(Kataglyphis::blasPartsOfModels(blasParts, scene->getModelCount()));
    std::vector<uint32_t> counts;
    counts.reserve(parts.size());
    for (const BlasPart &part : parts) {
        counts.push_back(static_cast<uint32_t>(std::max<std::size_t>(placesOf(*scene, part).size(), 1U)));
    }
    return Kataglyphis::meshFirstInstances(parts, counts);
}

bool Kataglyphis::VulkanRendererInternals::ASManager::canUpdateTLAS(const Kataglyphis::Scene *scene) const
{
    if (scene == nullptr || !tlas.vulkanAS || !tlas.instanceBuffer.getBuffer()
        || !tlas.updateScratchBuffer.getBuffer()) {
        return false;
    }
    const std::vector<std::shared_ptr<Model>> &models = scene->get_model_list();
    if (models.size() != tlasModels.size() || tlasBlas.size() > blas.size()) { return false; }
    for (std::size_t model_index = 0; model_index < models.size(); ++model_index) {
        if (tlasModels[model_index].lock() != models[model_index]) { return false; }
    }
    for (std::size_t i = 0; i < tlasBlas.size(); ++i) {
        if (blas[i].vulkanAS != tlasBlas[i]) { return false; }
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

bool Kataglyphis::VulkanRendererInternals::ASManager::recordPoseUpdate(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene *scene)
{
    if (!canUpdateTLAS(scene)) { return false; }
    std::vector<std::size_t> posed;
    for (std::size_t i = 0; i < tlasBlas.size(); ++i) {
        if (blasParts[i].posed) { posed.push_back(i); }
    }
    if (!posed.empty()) {
        const vk::Device logical = vulkanDevice->getLogicalDevice();
        // Sized once: each info points at its input's geometry.
        std::vector<BlasInput> inputs(posed.size());
        std::vector<vk::AccelerationStructureBuildGeometryInfoKHR> infos(posed.size());
        std::vector<const vk::AccelerationStructureBuildRangeInfoKHR *> ranges(posed.size());
        for (std::size_t i = 0; i < posed.size(); ++i) {
            const BlasPart &part = blasParts[posed[i]];
            const BottomLevelAccelerationStructure &structure = blas[posed[i]];
            inputs[i] = blasInputOf(vulkanDevice, *scene->get_model_list()[part.model], part);
            vk::BufferDeviceAddressInfo scratch_address_info{};
            scratch_address_info.buffer = structure.updateScratchBuffer.getBuffer();
            vk::AccelerationStructureBuildGeometryInfoKHR &info = infos[i];
            info.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
            info.flags = blasBuildFlags(true);
            info.mode = vk::BuildAccelerationStructureModeKHR::eUpdate;
            info.srcAccelerationStructure = structure.vulkanAS;
            info.dstAccelerationStructure = structure.vulkanAS;
            info.geometryCount = static_cast<uint32_t>(inputs[i].as_geometry.size());
            info.pGeometries = inputs[i].as_geometry.data();
            info.scratchData.deviceAddress = logical.getBufferAddress(scratch_address_info);
            ranges[i] = inputs[i].as_build_offset_info.data();
        }
        // The frames before this one traced them, and the last build or update wrote them and the same scratch.
        Kataglyphis::recordMemoryBarrier(commandBuffer,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eRayTracingShaderKHR
            | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
        commandBuffer.buildAccelerationStructuresKHR(static_cast<uint32_t>(infos.size()), infos.data(), ranges.data());
        blasUpdateCount += infos.size();
    }
    // After the BLAS's updates, as the instances' boxes follow from theirs, and after whatever traced or wrote the TLAS.
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eRayTracingShaderKHR
        | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
    // A pose moves vertices, never a place or a BLAS, so the instances stay as they were written.
    recordTLASRefit(commandBuffer);
    ++tlasUpdateCount;
    return true;
}

void Kataglyphis::VulkanRendererInternals::ASManager::recordInstanceUpdate(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene *scene)
{
    const std::vector<vk::AccelerationStructureInstanceKHR> instances =
      tlasInstances(*vulkanDevice, *scene, partMeshBases(*scene));

    // The last build read the instances and wrote the TLAS, and the frames before this one traced it.
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eRayTracingShaderKHR
        | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      vk::PipelineStageFlagBits2::eTransfer | vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eAccelerationStructureReadKHR
        | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
    // One command holds kMaxInlineUpdateBytes, and a move must reach the TLAS however many places the scene has.
    constexpr std::size_t kInstancesPerUpdate =
      Kataglyphis::kMaxInlineUpdateBytes / sizeof(vk::AccelerationStructureInstanceKHR);
    for (std::size_t first = 0; first < instances.size(); first += kInstancesPerUpdate) {
        const std::size_t count = std::min(kInstancesPerUpdate, instances.size() - first);
        commandBuffer.updateBuffer(tlas.instanceBuffer.getBuffer(),
          first * sizeof(vk::AccelerationStructureInstanceKHR),
          count * sizeof(vk::AccelerationStructureInstanceKHR),
          &instances[first]);
    }
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eShaderRead);
    ++instanceRewrites;
    recordTLASRefit(commandBuffer);
}

void Kataglyphis::VulkanRendererInternals::ASManager::recordTLASRefit(vk::CommandBuffer commandBuffer)
{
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
    // An update takes as many instances as the build did.
    range.primitiveCount = static_cast<uint32_t>(tlasInstanceCount);
    const vk::AccelerationStructureBuildRangeInfoKHR *ranges = &range;
    commandBuffer.buildAccelerationStructuresKHR(1, &update_info, &ranges);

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
        bla.updateScratchBuffer.cleanUp();
    }
    blas.clear();
    blasParts.clear();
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
  bool posed,
  BuildAccelerationStructure &build_as_structure,
  BlasInput &blas_input,
  vk::DeviceSize &current_scratch_size,
  vk::DeviceSize &current_size)
{
    build_as_structure.build_info.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
    build_as_structure.build_info.flags = blasBuildFlags(posed);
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

auto Kataglyphis::VulkanRendererInternals::ASManager::blasInputOf(const std::shared_ptr<VulkanDevice> &device,
  Model &model,
  const BlasPart &part) -> BlasInput
{
    BlasInput input;
    input.as_geometry.reserve(part.meshCount);
    input.as_build_offset_info.reserve(part.meshCount);
    for (uint32_t mesh = part.firstMesh; mesh < part.firstMesh + part.meshCount; ++mesh) {
        objectToVkGeometryKHR(
          device, model.getMesh(mesh), input.as_geometry.emplace_back(), input.as_build_offset_info.emplace_back());
    }
    return input;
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
    // eOpaque unless a material's alpha may let a ray through.
    acceleration_structure_geometry.flags =
      Kataglyphis::blasGeometryFlags(mesh->hasMaskedMaterial(), mesh->isAlphaBlended());

    acceleration_structure_build_range_info.primitiveCount = limits.primitiveCount;
    acceleration_structure_build_range_info.primitiveOffset = 0;
    acceleration_structure_build_range_info.firstVertex = 0;
    acceleration_structure_build_range_info.transformOffset = 0;
}