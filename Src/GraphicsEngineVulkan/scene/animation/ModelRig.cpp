module;

#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/animation/RigTypes.hpp"
#include "spdlog/spdlog.h"

module kataglyphis.vulkan.model_rig;

import kataglyphis.vulkan.animation_clock;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.model_animator;
import kataglyphis.vulkan.texture;

namespace Kataglyphis {

namespace {
    // A device-local copy of `data`, which the pose pass reads by the address returned.
    vk::DeviceAddress stageStorage(const std::shared_ptr<VulkanDevice> &device,
      VulkanBuffer &target,
      const char *name,
      std::span<const std::byte> data,
      UploadBatch &batch)
    {
        target.create(device,
          name,
          data.size(),
          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst
            | vk::BufferUsageFlagBits::eShaderDeviceAddress,
          vk::MemoryPropertyFlagBits::eDeviceLocal,
          vk::MemoryAllocateFlagBits::eDeviceAddress);
        const std::span<std::byte> staged = batch.stageBuffer(target.getBuffer(), data.size());
        if (staged.empty()) {
            spdlog::error("ModelRig: upload failed; {} left unwritten.", name);
        } else {
            std::memcpy(staged.data(), data.data(), data.size());
        }
        return device->getBufferDeviceAddress(vk::BufferDeviceAddressInfo{ target.getBuffer() });
    }
}// namespace

ModelRig::ModelRig(const ParsedRig &parsed) : animator(parsed.animator), clips(parsed.clips), parts(parsed.parts) {}

ModelRig::~ModelRig() { cleanUp(); }

void ModelRig::cleanUp()
{
    vertices.cleanUp();
    deltas.cleanUp();
    lastPositions.cleanUp();
}

std::size_t ModelRig::uploadBytes(const ParsedRig &parsed)
{ return parsed.vertices.size_bytes() + parsed.deltas.size_bytes(); }

std::unique_ptr<ModelRig>
  ModelRig::upload(const std::shared_ptr<VulkanDevice> &device, const ParsedRig &parsed, UploadBatch &batch)
{
    std::unique_ptr<ModelRig> rig(new ModelRig(parsed));
    // A clip that moves lights alone has no vertices.
    if (parsed.vertices.empty()) { return rig; }
    if (!device->supportsBufferDeviceAddress()) {
        spdlog::warn("ModelRig: the device has no buffer addresses, so the model keeps its file's pose.");
        return nullptr;
    }
    rig->verticesStart = stageStorage(device, rig->vertices, "rig vertices", std::as_bytes(parsed.vertices), batch);
    // Unwritten until the first pose, before which nothing moves.
    rig->lastPositions.create(device,
      "rig last positions",
      parsed.vertices.size() * kLastPositionStride,
      vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eVertexBuffer
        | vk::BufferUsageFlagBits::eShaderDeviceAddress,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      vk::MemoryAllocateFlagBits::eDeviceAddress);
    rig->lastPositionsStart =
      device->getBufferDeviceAddress(vk::BufferDeviceAddressInfo{ rig->lastPositions.getBuffer() });
    if (!parsed.deltas.empty()) {
        rig->deltasStart = stageStorage(device, rig->deltas, "rig morph deltas", std::as_bytes(parsed.deltas), batch);
    }
    return rig;
}

PoseChange ModelRig::pose(const AnimationClock &clock)
{
    const PoseChange change = animator.pose(clock.clip, clock.timeS);
    if (change.meshes) { poses = animator.meshPoses(); }
    return change;
}

vk::DeviceAddress ModelRig::vertexAddress(const RigPart &part) const
{ return verticesStart + part.firstVertex * sizeof(RigVertex); }

vk::DeviceAddress ModelRig::deltaAddress(const RigPart &part) const
{ return deltasStart + part.firstDelta * sizeof(RigDelta); }

vk::DeviceAddress ModelRig::lastPositionAddress(const RigPart &part) const
{ return lastPositionsStart + lastPositionOffset(part); }

}// namespace Kataglyphis
