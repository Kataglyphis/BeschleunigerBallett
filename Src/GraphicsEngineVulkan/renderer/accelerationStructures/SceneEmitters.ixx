module;

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "renderer/accelerationStructures/EmitterTables.hpp"
#include "scene/ModelEmitters.hpp"

export module kataglyphis.vulkan.scene_emitters;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.mapped_array;
import kataglyphis.vulkan.scene;

export namespace Kataglyphis::VulkanRendererInternals {

// What the path tracer draws glowing surfaces by, as scene_emitters.slang reads it, kept for each swapchain image.
class SceneEmitters
{
  public:
    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t imageCount);
    // A new swapchain image count: each image has the places of its own frame.
    void recreateFrameResources(uint32_t imageCount);

    // Whether anything in `scene` glows.
    [[nodiscard]] static bool holds(const Kataglyphis::Scene &scene);
    // Brings the image's buffers to where the models stand; call only once the image's last frame is done.
    // `firstInstances` names each mesh's first instance in what the rays walk; empty for a frame that draws nothing.
    [[nodiscard]] bool
      build(uint32_t imageIndex, const Kataglyphis::Scene &scene, std::span<const uint32_t> firstInstances);
    // How many places the last build's frame draws from; 0 for none.
    [[nodiscard]] uint32_t places() const { return drawnPlaces; }

    // For EMITTER_PLACES_BINDING, EMITTER_OBJECTS_BINDING and EMITTER_CELLS_BINDING, after a build that succeeded.
    [[nodiscard]] vk::Buffer placeBuffer(uint32_t imageIndex) const { return frames[imageIndex].places.getBuffer(); }
    [[nodiscard]] vk::Buffer objectBuffer(uint32_t imageIndex) const { return frames[imageIndex].objects.getBuffer(); }
    [[nodiscard]] vk::Buffer cellBuffer(uint32_t imageIndex) const { return frames[imageIndex].cells.getBuffer(); }

  private:
    struct FrameTables
    {
        MappedArray places;
        MappedArray objects;
        MappedArray cells;
        // The revisions they hold, 0 for a placeholder.
        std::uint64_t placesRevision = 0;
        std::uint64_t cellsRevision = 0;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    std::vector<FrameTables> frames;

    // The models whose cells are joined, held so that no other parse takes their address.
    std::vector<std::shared_ptr<const ModelEmitters>> joinedModels;
    SceneEmitterCells joined;
    std::uint64_t cellsRevision = 0;
    EmitterPlaces placed;
    std::vector<std::uint8_t> records;
    std::uint64_t placesRevision = 0;
    uint32_t drawnPlaces = 0;

    void follow(const Kataglyphis::Scene &scene, std::span<const uint32_t> firstInstances);
    [[nodiscard]] bool writePlaceholders(FrameTables &frame, uint32_t imageIndex);
};

}// namespace Kataglyphis::VulkanRendererInternals
