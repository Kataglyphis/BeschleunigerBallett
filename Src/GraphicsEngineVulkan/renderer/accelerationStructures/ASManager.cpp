module;
#include "common/ImageBarrierHelper.hpp"
#include "common/Utilities.hpp"
#include "renderer/accelerationStructures/BlasCompaction.hpp"
#include "renderer/accelerationStructures/BlasGeometryLimits.hpp"
#include "renderer/accelerationStructures/BlasReuse.hpp"
#include "renderer/accelerationStructures/BottomLevelAccelerationStructure.hpp"
#include "renderer/accelerationStructures/TlasInstance.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <spdlog/spdlog.h>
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
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.buffer_manager;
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
    if (scene == nullptr || scene->getModelCount() == 0) { return; }
    // An addModel or a finished async load appends, so only the new model builds; a reload replaces model 0.
    destroyBLASFrom(Kataglyphis::reusableBlasPrefix(blasModels, scene->get_model_list()));
    if (!createBLAS(device, commandPool, scene)) {
        spdlog::error(
          "ASManager::createASForScene: BLAS build failed; no acceleration structure this scene change; ray "
          "tracing and path tracing will keep the previous TLAS.");
        return;
    }
    createTLAS(device, commandPool, scene);
}

bool Kataglyphis::VulkanRendererInternals::ASManager::createBLAS(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  Kataglyphis::Scene *scene)
{
    const std::size_t first = blas.size();
    if (first >= scene->getModelCount()) { return true; }
    const std::size_t new_count = scene->getModelCount() - first;

    std::vector<BlasInput> blas_input(new_count);

    for (std::size_t input_index = 0; input_index < new_count; input_index++) {
        std::shared_ptr<Model> const mesh_model = scene->get_model_list()[first + input_index];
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

    VulkanBuffer scratchBuffer;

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

    vk::CommandBuffer command_buffer = Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(
      device->getLogicalDevice(), commandPool);
    if (!command_buffer) {
        spdlog::error("ASManager::createBLAS: failed to begin command buffer, skipping BLAS build.");
        scratchBuffer.cleanUp();
        return false;
    }

    for (std::size_t i = 0; i < new_count; i++) {
        createSingleBlas(device, command_buffer, build_as_structures[i], scratch_buffer_address, first + i);

        // The next model's build writes the same scratch buffer, so a read-only dst scope left a WAW (sync validation).
        Kataglyphis::recordMemoryBarrier(command_buffer,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
          vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
          vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
    }

    bool const build_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(
      device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), command_buffer);
    if (!build_submitted) {
        spdlog::error(
          "ASManager::createBLAS: failed to submit BLAS build commands for {} model(s); no "
          "acceleration structures were built.",
          new_count);
        scratchBuffer.cleanUp();
        return false;
    }

    for (std::size_t i = 0; i < new_count; i++) {
        blas.emplace_back(std::move(build_as_structures[i].single_blas));
        blasModels.emplace_back(scene->get_model_list()[first + i]);
    }
    blasBuildCount += new_count;

    scratchBuffer.cleanUp();

    compactBLAS(device, commandPool, first);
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
}

auto Kataglyphis::VulkanRendererInternals::ASManager::getBlasHandles() const
  -> std::vector<vk::AccelerationStructureKHR>
{
    std::vector<vk::AccelerationStructureKHR> handles;
    handles.reserve(blas.size());
    for (auto const &entry : blas) { handles.push_back(entry.vulkanAS); }
    return handles;
}

void Kataglyphis::VulkanRendererInternals::ASManager::compactBLAS(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  std::size_t first)
{
    if (first >= blas.size()) { return; }
    vk::Device const logical = device->getLogicalDevice();
    auto const count = static_cast<uint32_t>(blas.size() - first);

    // 1. Query compacted sizes; legal only after the (synchronous) build, for eAllowCompaction structures.
    vk::QueryPoolCreateInfo query_pool_create_info{};
    query_pool_create_info.queryType = vk::QueryType::eAccelerationStructureCompactedSizeKHR;
    query_pool_create_info.queryCount = count;
    vk::QueryPool const query_pool =
      vkCheck(logical.createQueryPool(query_pool_create_info), "Failed to create query pool for BLAS compaction!");
    debug::nameObject(logical, query_pool, "blas compaction sizes");

    std::vector<vk::AccelerationStructureKHR> handles;
    handles.reserve(count);
    for (uint32_t i = 0; i < count; ++i) { handles.push_back(blas[first + i].vulkanAS); }

    vk::CommandBuffer query_cmd =
      Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(logical, commandPool);
    if (!query_cmd) {
        spdlog::error("ASManager::compactBLAS: failed to begin query command buffer, keeping uncompacted BLAS.");
        logical.destroyQueryPool(query_pool);
        return;
    }
    query_cmd.resetQueryPool(query_pool, 0, count);
    query_cmd.writeAccelerationStructuresPropertiesKHR(
      count, handles.data(), vk::QueryType::eAccelerationStructureCompactedSizeKHR, query_pool, 0);
    bool const query_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(
      logical, commandPool, device->getGraphicsQueue(), query_cmd);
    if (!query_submitted) {
        spdlog::error(
          "ASManager::compactBLAS: failed to submit compacted-size query commands; keeping uncompacted BLAS.");
        logical.destroyQueryPool(query_pool);
        return;
    }

    std::vector<vk::DeviceSize> compacted_sizes(count);
    vk::Result const query_result = logical.getQueryPoolResults(query_pool,
      0,
      count,
      count * sizeof(vk::DeviceSize),
      compacted_sizes.data(),
      sizeof(vk::DeviceSize),
      vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
    if (query_result != vk::Result::eSuccess) {
        spdlog::warn(
          "ASManager: compacted-size query failed ({}); keeping uncompacted BLAS.", static_cast<int>(query_result));
        logical.destroyQueryPool(query_pool);
        return;
    }

    if (!Kataglyphis::compactedSizesAreUsable(compacted_sizes)) {
        spdlog::warn("ASManager: driver reported an empty or 0-byte compacted BLAS size; keeping uncompacted BLAS.");
        logical.destroyQueryPool(query_pool);
        return;
    }

    // 2. Copy each BLAS into a right-sized replacement.
    std::vector<BottomLevelAccelerationStructure> compacted(count);
    vk::CommandBuffer copy_cmd =
      Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(logical, commandPool);
    if (!copy_cmd) {
        spdlog::error("ASManager::compactBLAS: failed to begin copy command buffer, keeping uncompacted BLAS.");
        logical.destroyQueryPool(query_pool);
        return;
    }
    vk::DeviceSize total_compacted = 0;
    for (uint32_t i = 0; i < count; ++i) {
        total_compacted += compacted_sizes[i];

        compacted[i].vulkanBuffer.create(device,
          debug::ObjectName("blas", first + i),
          compacted_sizes[i],
          vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress
            | vk::BufferUsageFlagBits::eTransferDst,
          vk::MemoryPropertyFlagBits::eDeviceLocal,
          vk::MemoryAllocateFlagBits::eDeviceAddress);

        vk::AccelerationStructureCreateInfoKHR create_info{};
        create_info.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
        create_info.size = compacted_sizes[i];
        create_info.buffer = compacted[i].vulkanBuffer.getBuffer();
        compacted[i].vulkanAS = vkCheck(
          logical.createAccelerationStructureKHR(create_info), "Failed to create compacted acceleration structure!");
        debug::nameObject(logical, compacted[i].vulkanAS, debug::ObjectName("blas", first + i));

        vk::CopyAccelerationStructureInfoKHR copy_info{};
        copy_info.src = blas[first + i].vulkanAS;
        copy_info.dst = compacted[i].vulkanAS;
        copy_info.mode = vk::CopyAccelerationStructureModeKHR::eCompact;
        copy_cmd.copyAccelerationStructureKHR(copy_info);
    }
    bool const copy_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(
      logical, commandPool, device->getGraphicsQueue(), copy_cmd);
    if (!copy_submitted) {
        spdlog::error("ASManager::compactBLAS: failed to submit BLAS copy commands; keeping uncompacted BLAS.");
        for (uint32_t i = 0; i < count; ++i) {
            logical.destroyAccelerationStructureKHR(compacted[i].vulkanAS);
            compacted[i].vulkanBuffer.cleanUp();
        }
        logical.destroyQueryPool(query_pool);
        return;
    }

    // 3. The submit was synchronous, so the originals can go; the TLAS is built later from the new addresses.
    for (uint32_t i = 0; i < count; ++i) {
        logical.destroyAccelerationStructureKHR(blas[first + i].vulkanAS);
        blas[first + i].vulkanBuffer.cleanUp();
        blas[first + i] = std::move(compacted[i]);
    }
    logical.destroyQueryPool(query_pool);

    spdlog::info("ASManager: compacted {} BLAS, {} bytes total after compaction.", count, total_compacted);
}

void Kataglyphis::VulkanRendererInternals::ASManager::createTLAS(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  Kataglyphis::Scene *scene)
{
    if (blas.size() < scene->getModelCount()) {
        spdlog::error(
          "ASManager::createTLAS: fewer BLAS ({}) than models ({}); a prior BLAS build failed, skipping TLAS "
          "build and keeping the previous TLAS.",
          blas.size(),
          scene->getModelCount());
        return;
    }

    // instanceCustomIndex is the flat index of the model's first mesh, not model_index; shaders add GeometryIndex().
    const std::vector<uint32_t> mesh_base_offsets = Kataglyphis::meshBaseOffsets(scene->getMeshCountPerModel());
    if (!Kataglyphis::meshBasesFitInstanceCustomIndex(mesh_base_offsets)) {
        spdlog::error(
          "ASManager::createTLAS: the last model's first mesh ({}) is past instanceCustomIndex's 24 bits, skipping "
          "TLAS build and keeping the previous TLAS.",
          mesh_base_offsets.back());
        return;
    }

    releaseTLAS();

    const std::vector<vk::AccelerationStructureInstanceKHR> tlas_instances =
      tlasInstances(*device, *scene, mesh_base_offsets);

    vk::CommandBuffer command_buffer = Kataglyphis::VulkanRendererInternals::CommandBufferManager::beginCommandBuffer(
      device->getLogicalDevice(), commandPool);
    if (!command_buffer) {
        spdlog::error("ASManager::createTLAS: failed to begin command buffer, skipping TLAS build.");
        return;
    }

    VulkanBuffer &geometryInstanceBuffer = tlas.instanceBuffer;

    if (!vulkanBufferManager.createBufferAndUploadVectorOnDevice(device,
          commandPool,
          geometryInstanceBuffer,
          "tlas instances",
          vk::BufferUsageFlagBits::eShaderDeviceAddress
            | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
            | vk::BufferUsageFlagBits::eTransferDst,
          vk::MemoryPropertyFlagBits::eDeviceLocal,
          tlas_instances,
          vk::MemoryAllocateFlagBits::eDeviceAddress)) {
        spdlog::error("ASManager::createTLAS: geometry instance buffer upload failed, skipping TLAS build.");
        return;
    }

    vk::BufferDeviceAddressInfo geometry_instance_buffer_device_address_info{};
    geometry_instance_buffer_device_address_info.buffer = geometryInstanceBuffer.getBuffer();

    vk::DeviceAddress const geometry_instance_buffer_address =
      VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(device->getLogicalDevice()),
        reinterpret_cast<VkBufferDeviceAddressInfo *>(&geometry_instance_buffer_device_address_info));

    // The build reads its instance buffer as a shader read (vkCmdBuildAccelerationStructuresKHR's input-buffer rule).
    Kataglyphis::recordMemoryBarrier(command_buffer,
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

    VulkanBuffer scratchBuffer;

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

    command_buffer.buildAccelerationStructuresKHR(
      1, &acceleration_structure_build_geometry_info, &acceleration_structure_build_range_infos);

    bool const build_submitted = Kataglyphis::VulkanRendererInternals::CommandBufferManager::endAndSubmitCommandBuffer(
      device->getLogicalDevice(), commandPool, device->getGraphicsQueue(), command_buffer);
    scratchBuffer.cleanUp();
    if (!build_submitted) {
        // The only signal: the TLAS handle exists but was never built, and the next traced frame reads it.
        spdlog::error(
          "ASManager::createTLAS: failed to submit TLAS build commands; the top-level "
          "acceleration structure handle exists but was never built.");
        return;
    }
    ++tlasBuildCount;
    tlasModels.assign(scene->get_model_list().begin(), scene->get_model_list().end());
    tlasBlas.clear();
    for (std::size_t model_index = 0; model_index < scene->getModelCount(); ++model_index) {
        tlasBlas.push_back(blas[model_index].vulkanAS);
    }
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

    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
      vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
      vk::PipelineStageFlagBits2::eRayTracingShaderKHR | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eAccelerationStructureReadKHR);
    ++tlasUpdateCount;
    return true;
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

    // Release the reusable staging buffer while the VMA allocator is alive.
    vulkanBufferManager.cleanUp();

    releaseTLAS();
    retired.release(vulkanDevice->getLogicalDevice());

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