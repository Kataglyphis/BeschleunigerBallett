// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/accelerationStructures/EmitterTables.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/emitters.h"

namespace Kataglyphis::VulkanRendererInternals {

namespace {
    namespace ox = kataglyphis::oxidant::emitters;
}// namespace

auto emitterRecords(std::span<const PlacedEmitter> placed) -> std::vector<std::uint8_t>
{
    std::vector<ox::Placed> places;
    places.reserve(placed.size());
    for (const PlacedEmitter &from : placed) {
        ox::Placed place{};
        // Both sides are column-major.
        std::copy_n(glm::value_ptr(from.world), place.world.size(), place.world.begin());
        place.head = from.mesh.head;
        place.light = from.mesh.light;
        place.object = from.object;
        place.place = from.place;
        places.push_back(place);
    }
    const rust::Vec<std::uint8_t> records =
      ox::place_emitters(rust::Slice<const ox::Placed>(places.data(), places.size()));
    return { records.data(), records.data() + records.size() };
}

auto joinEmitterCells(std::span<const std::shared_ptr<const ModelEmitters>> models) -> SceneEmitterCells
{
    SceneEmitterCells joined;
    for (const std::shared_ptr<const ModelEmitters> &model : models) {
        joined.headBases.push_back(static_cast<std::uint32_t>(joined.words.size() / ModelEmitters::kCellWords));
        if (model != nullptr) { joined.words.insert(joined.words.end(), model->cells.begin(), model->cells.end()); }
    }
    return joined;
}

}// namespace Kataglyphis::VulkanRendererInternals
