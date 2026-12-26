module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

#include "renderer/accelerationStructures/EmitterTables.hpp"
#include "scene/MeshInstances.hpp"
#include "scene/ModelEmitters.hpp"

module kataglyphis.vulkan.scene_emitters;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.mapped_array;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.scene;

namespace {
auto bytesOf(std::span<const std::uint32_t> words) -> std::span<const std::uint8_t>
{ return { reinterpret_cast<const std::uint8_t *>(words.data()), words.size_bytes() }; }
}// namespace

void Kataglyphis::VulkanRendererInternals::SceneEmitters::init(const std::shared_ptr<VulkanDevice> &in_device,
  uint32_t imageCount)
{
    device = in_device;
    recreateFrameResources(imageCount);
}

void Kataglyphis::VulkanRendererInternals::SceneEmitters::recreateFrameResources(uint32_t imageCount)
{
    // Filled by the image's first path-traced frame.
    frames.resize(imageCount);
}

auto Kataglyphis::VulkanRendererInternals::SceneEmitters::holds(const Kataglyphis::Scene &scene) -> bool
{
    return std::ranges::any_of(
      scene.get_model_list(), [](const std::shared_ptr<Model> &model) { return model->getEmitters() != nullptr; });
}

auto Kataglyphis::VulkanRendererInternals::SceneEmitters::build(uint32_t imageIndex,
  const Kataglyphis::Scene &scene,
  std::span<const uint32_t> firstInstances) -> bool
{
    drawnPlaces = 0;
    if (!device || imageIndex >= frames.size()) { return false; }
    FrameTables &frame = frames[imageIndex];
    if (!frame.places.getBuffer() && !writePlaceholders(frame, imageIndex)) { return false; }
    if (firstInstances.empty()) { return true; }

    follow(scene, firstInstances);
    if (records.empty()) { return true; }
    if (frame.cellsRevision != cellsRevision) {
        if (!frame.cells.write(device, debug::ObjectName("emitter cells", imageIndex), bytesOf(joined.words))) {
            return false;
        }
        frame.cellsRevision = cellsRevision;
    }
    if (frame.placesRevision != placesRevision) {
        if (!frame.places.write(device, debug::ObjectName("emitter places", imageIndex), records)
            || !frame.objects.write(
              device, debug::ObjectName("emitter objects", imageIndex), bytesOf(placed.objects))) {
            return false;
        }
        frame.placesRevision = placesRevision;
    }
    drawnPlaces = static_cast<uint32_t>(records.size() / kEmitterRecordBytes);
    return true;
}

void Kataglyphis::VulkanRendererInternals::SceneEmitters::follow(const Kataglyphis::Scene &scene,
  std::span<const uint32_t> firstInstances)
{
    const std::vector<std::shared_ptr<Model>> &models = scene.get_model_list();
    std::vector<std::shared_ptr<const ModelEmitters>> emitters;
    for (const std::shared_ptr<Model> &model : models) { emitters.push_back(model->getEmitters()); }
    if (emitters != joinedModels) {
        joined = joinEmitterCells(emitters);
        joinedModels = std::move(emitters);
        ++cellsRevision;
    }

    EmitterPlaces now;
    for (std::size_t index = 0; index < models.size(); ++index) {
        Model &model = *models[index];
        const std::size_t first = now.objects.size();
        // Only a list of another scene is too short, and an object without an entry must not be read.
        if (firstInstances.size() < first + model.getMeshCount()) {
            now = {};
            break;
        }
        now.addModel(joinedModels[index].get(),
          joined.headBases[index],
          model.getModel(),
          firstInstances.subspan(first, model.getMeshCount()),
          [&model](std::size_t mesh) { return model.getMesh(mesh)->getInstances().places; });
    }
    // A still scene keeps its tables, which takes a sort of all places to make.
    if (placesRevision > 0 && now == placed) { return; }
    placed = std::move(now);
    records = emitterRecords(placed.placed);
    ++placesRevision;
}

auto Kataglyphis::VulkanRendererInternals::SceneEmitters::writePlaceholders(FrameTables &frame, uint32_t imageIndex)
  -> bool
{
    // The shader names all three buffers, also where a frame reads none of them.
    constexpr std::array<std::uint8_t, kEmitterRecordBytes> nothing{};
    return frame.places.write(device, debug::ObjectName("emitter places", imageIndex), nothing)
           && frame.objects.write(device, debug::ObjectName("emitter objects", imageIndex), nothing)
           && frame.cells.write(device, debug::ObjectName("emitter cells", imageIndex), nothing);
}
