module;

#include <cstddef>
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
    const UploadBatch::StagedStorage vertices =
      batch.stageStorage(rig->vertices, "rig vertices", std::as_bytes(parsed.vertices));
    // Without them the model keeps its file's pose too.
    if (!vertices.written) { return nullptr; }
    rig->verticesStart = vertices.address;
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
        const UploadBatch::StagedStorage deltas =
          batch.stageStorage(rig->deltas, "rig morph deltas", std::as_bytes(parsed.deltas));
        if (!deltas.written) { return nullptr; }
        rig->deltasStart = deltas.address;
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
