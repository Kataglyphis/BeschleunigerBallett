#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "scene/ModelEmitters.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// The first instance of a mesh that no ray meets, which must not send light either.
inline constexpr std::uint32_t kNoInstance = 0xFFFFFFFFU;
// An object's entry where it is never drawn: with any instance of a TLAS on top it lies past every table.
inline constexpr std::uint32_t kNoEmitterPlace = 0x80000000U;

// One place of a glowing mesh.
struct PlacedEmitter
{
    glm::mat4 world{ 1.0F };
    // The mesh's among the scene's cells.
    MeshEmitters mesh{};
    // The mesh among the scene's, and the instance a ray meets it as.
    std::uint32_t object = 0;
    std::uint32_t place = 0;

    friend auto operator==(const PlacedEmitter &a, const PlacedEmitter &b) -> bool
    {
        return a.world == b.world && a.mesh.head == b.mesh.head && a.mesh.light == b.mesh.light && a.object == b.object
               && a.place == b.place;
    }
};

// Where a scene's glowing meshes stand.
struct EmitterPlaces
{
    std::vector<PlacedEmitter> placed{};
    // Per object what a hit's instance is added to for its place in `placed`; the sum may wrap around.
    std::vector<std::uint32_t> objects{};

    // Adds the scene's next model; `firstInstances` holds each of its meshes' first instance, `headBase` its cells'
    // first among the scene's, and `placesOf(mesh)` gives the transforms a mesh is repeated at, none for one place.
    template<typename PlacesOf>
    void addModel(const ModelEmitters *emitters,
      std::uint32_t headBase,
      const glm::mat4 &model,
      std::span<const std::uint32_t> firstInstances,
      PlacesOf &&placesOf)
    {
        for (std::size_t mesh = 0; mesh < firstInstances.size(); ++mesh) {
            const auto object = static_cast<std::uint32_t>(objects.size());
            const std::uint32_t first = firstInstances[mesh];
            objects.push_back(kNoEmitterPlace);
            if (emitters == nullptr || mesh >= emitters->meshes.size() || first == kNoInstance) { continue; }
            MeshEmitters own = emitters->meshes[mesh];
            if (!(own.light > 0.0F)) { continue; }
            own.head += headBase;
            objects.back() = static_cast<std::uint32_t>(placed.size()) - first;
            const std::span<const glm::mat4> places = placesOf(mesh);
            if (places.empty()) { placed.push_back({ .world = model, .mesh = own, .object = object, .place = first }); }
            for (const glm::mat4 &place : places) {
                const std::uint32_t instance = static_cast<std::uint32_t>(placed.size()) - objects.back();
                placed.push_back({ .world = model * place, .mesh = own, .object = object, .place = instance });
            }
        }
    }

    friend auto operator==(const EmitterPlaces &, const EmitterPlaces &) -> bool = default;
};

// scene_emitters.slang's EmitterPlace for each of `placed`, through OxidANT; empty when none of them can be drawn.
[[nodiscard]] auto emitterRecords(std::span<const PlacedEmitter> placed) -> std::vector<std::uint8_t>;
inline constexpr std::size_t kEmitterRecordBytes = 128;

// The models' cells one behind the other, and where each model's begin.
struct SceneEmitterCells
{
    std::vector<std::uint32_t> words{};
    std::vector<std::uint32_t> headBases{};
};
[[nodiscard]] auto joinEmitterCells(std::span<const std::shared_ptr<const ModelEmitters>> models) -> SceneEmitterCells;

}// namespace Kataglyphis::VulkanRendererInternals
