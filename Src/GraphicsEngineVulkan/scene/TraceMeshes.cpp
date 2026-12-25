module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "oxidant_bridge/gltf.h"

module kataglyphis.vulkan.trace_meshes;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.model_animator;
import kataglyphis.vulkan.texture;

namespace Kataglyphis {

namespace {
    namespace ox = kataglyphis::oxidant::gltf;

    // Every Vulkan 1.3 device allocates this much at once.
    constexpr std::size_t kMaxTraceBufferBytes = std::size_t{ 1 } << 30U;

    glm::vec3 toVec3(const std::array<float, 3> &value) { return { value[0], value[1], value[2] }; }

    std::span<const std::uint8_t> view(rust::Slice<const std::uint8_t> bytes) { return { bytes.data(), bytes.size() }; }

    bool traceable(const ox::TraceMesh &mesh, const char *kind)
    {
        const std::size_t bytes = mesh.triangle_bytes().size();
        if (bytes > kMaxTraceBufferBytes || mesh.node_bytes().size() > kMaxTraceBufferBytes) {
            spdlog::error("The model's {} meshes need {} MiB of triangles, too many for one buffer; no ray hits them.",
              kind,
              bytes >> 20U);
            return false;
        }
        return bytes > 0;
    }

    // The mesh's box and first mesh; the addresses are the caller's to fill.
    TracePlacement placementOf(const ox::TraceMesh &mesh)
    {
        const ox::GltfBounds bounds = mesh.traced_bounds();
        return TracePlacement{ .min = toVec3(bounds.min),
            .max = toVec3(bounds.max),
            .nodes = 0,
            .triangles = 0,
            .firstMesh = static_cast<std::uint32_t>(mesh.first_range()) };
    }
}// namespace

struct ParsedTraceMeshes::Held
{
    rust::Box<ox::TraceMesh> still;
    rust::Box<ox::TraceMesh> moving;
};

ParsedTraceMeshes::ParsedTraceMeshes(ox::GltfModel &parsed)
  : held(std::make_unique<Held>(std::move(parsed.still_mesh), std::move(parsed.moving_mesh)))
{}

ParsedTraceMeshes::~ParsedTraceMeshes() = default;

std::size_t ParsedTraceMeshes::uploadBytes() const
{ return held->still->node_bytes().size() + held->still->triangle_bytes().size(); }

struct TraceMeshes::Moving
{ rust::Box<ox::TraceMesh> mesh; };

TraceMeshes::TraceMeshes(std::shared_ptr<VulkanDevice> in_device)// DEVICE_SINK_OK: moved into member
  : device(std::move(in_device))
{}

TraceMeshes::~TraceMeshes() = default;

std::unique_ptr<TraceMeshes>
  TraceMeshes::upload(const std::shared_ptr<VulkanDevice> &device, const ParsedTraceMeshes &parsed, UploadBatch &batch)
{
    std::unique_ptr<TraceMeshes> meshes(new TraceMeshes(device));
    const ox::TraceMesh &still = *parsed.held->still;
    if (traceable(still, "still")) {
        const UploadBatch::StagedStorage nodes =
          batch.stageStorage(meshes->stillNodes, "trace nodes", std::as_bytes(view(still.node_bytes())));
        const UploadBatch::StagedStorage triangles =
          batch.stageStorage(meshes->stillTriangles, "trace triangles", std::as_bytes(view(still.triangle_bytes())));
        // A tree of undefined nodes could keep a ray walking for ever.
        if (nodes.written && triangles.written) {
            meshes->still = placementOf(still);
            meshes->still.nodes = nodes.address;
            meshes->still.triangles = triangles.address;
        }
    }
    const ox::TraceMesh &moving = *parsed.held->moving;
    if (traceable(moving, "moving")) { meshes->moving = std::make_unique<Moving>(moving.another_mesh()); }
    if (!meshes->still.traceable() && meshes->moving == nullptr) { return nullptr; }
    return meshes;
}

vk::DeviceAddress TraceMeshes::writeMapped(VulkanBuffer &target, const char *name, std::span<const std::uint8_t> bytes)
{
    // A pose changes no size, so a copy is created once.
    if (!target.getBuffer()) {
        target.create(device,
          name,
          bytes.size(),
          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
          vk::MemoryAllocateFlagBits::eDeviceAddress,
          vk::MemoryPropertyFlagBits::eDeviceLocal);
    }
    void *const mapped = target.getMappedData();
    if (mapped == nullptr) {
        spdlog::error("TraceMeshes: {} are not mapped; no ray hits the moving meshes.", name);
        return 0;
    }
    std::memcpy(mapped, bytes.data(), bytes.size());
    return device->getBufferDeviceAddress(vk::BufferDeviceAddressInfo{ target.getBuffer() });
}

std::vector<TracePlacement> TraceMeshes::place(std::uint32_t imageIndex, const ModelAnimator *animator)
{
    std::vector<TracePlacement> placed;
    if (still.traceable()) { placed.push_back(still); }
    if (moving == nullptr) { return placed; }

    if (std::exchange(poseStale, false) && animator != nullptr) {
        animator->movePosed(*moving->mesh);
        ++pose;
    }
    if (imageIndex >= frames.size()) { frames.resize(imageIndex + std::size_t{ 1 }); }
    FrameCopy &copy = frames[imageIndex];
    if (copy.pose != pose) {
        copy.placement = placementOf(*moving->mesh);
        copy.placement.nodes = writeMapped(copy.nodes, "moving trace nodes", view(moving->mesh->node_bytes()));
        copy.placement.triangles =
          writeMapped(copy.triangles, "moving trace triangles", view(moving->mesh->triangle_bytes()));
        copy.pose = pose;
    }
    if (copy.placement.traceable()) { placed.push_back(copy.placement); }
    return placed;
}

}// namespace Kataglyphis
