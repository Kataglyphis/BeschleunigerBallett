module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

#include "oxidant_bridge/trace_scene.h"

module kataglyphis.vulkan.compute_bvh;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.trace_meshes;

namespace {
namespace ox = kataglyphis::oxidant::trace_scene;

auto placed(const glm::mat4 &world, const Kataglyphis::TracePlacement &mesh, uint32_t first_object) -> ox::Placed
{
    ox::Placed place{};
    // Both sides are column-major.
    std::copy_n(glm::value_ptr(world), place.world.size(), place.world.begin());
    place.min = { mesh.min.x, mesh.min.y, mesh.min.z };
    place.max = { mesh.max.x, mesh.max.y, mesh.max.z };
    place.nodes = mesh.nodes;
    place.triangles = mesh.triangles;
    place.first_object = first_object + mesh.firstMesh;
    return place;
}
}// namespace

Kataglyphis::VulkanRendererInternals::ComputeBvh::ComputeBvh() = default;

void Kataglyphis::VulkanRendererInternals::ComputeBvh::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t imageCount)
{
    device = in_device;
    recreateFrameResources(imageCount);
}

void Kataglyphis::VulkanRendererInternals::ComputeBvh::recreateFrameResources(uint32_t imageCount)
{
    // Filled by the image's first traced frame, so a raster session costs nothing.
    frames.resize(imageCount);
}

auto Kataglyphis::VulkanRendererInternals::ComputeBvh::holds(const Kataglyphis::Scene &scene) -> bool
{
    return std::ranges::any_of(
      scene.get_model_list(), [](const std::shared_ptr<Model> &model) { return model->hasTraceMeshes(); });
}

auto Kataglyphis::VulkanRendererInternals::ComputeBvh::build(uint32_t imageIndex, const Kataglyphis::Scene &scene)
  -> bool
{
    if (!device || imageIndex >= frames.size()) { return false; }
    std::vector<ox::Placed> places;
    uint32_t first_object = 0;
    for (const std::shared_ptr<Model> &model : scene.get_model_list()) {
        for (const TracePlacement &mesh : model->placeTraceMeshes(imageIndex)) {
            places.push_back(placed(model->getModel(), mesh, first_object));
        }
        first_object += model->getMeshCount();
    }
    const ox::TopLevel top = ox::build_top_level(rust::Slice<const ox::Placed>(places.data(), places.size()));
    // Without a root the kernel would walk whatever the buffers held before.
    if (top.nodes.empty()) { return false; }
    FrameTopLevel &frame = frames[imageIndex];
    return write(frame.nodes, debug::ObjectName("trace top nodes", imageIndex), { top.nodes.data(), top.nodes.size() })
           && write(frame.instances,
             debug::ObjectName("trace instances", imageIndex),
             { top.instances.data(), top.instances.size() });
}

auto Kataglyphis::VulkanRendererInternals::ComputeBvh::write(MappedArray &target,
  const debug::ObjectName &name,
  std::span<const std::uint8_t> bytes) -> bool
{
    if (target.capacity < bytes.size()) {
        target.buffer.create(device,
          name,
          bytes.size(),
          vk::BufferUsageFlagBits::eStorageBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
          {},
          vk::MemoryPropertyFlagBits::eDeviceLocal);
        target.capacity = bytes.size();
    }
    if (target.buffer.getMappedData() == nullptr) { return false; }
    std::memcpy(target.buffer.getMappedData(), bytes.data(), bytes.size());
    return true;
}

void Kataglyphis::VulkanRendererInternals::ComputeBvh::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    frames.clear();
    device.reset();
}

Kataglyphis::VulkanRendererInternals::ComputeBvh::~ComputeBvh() { cleanUp(); }
