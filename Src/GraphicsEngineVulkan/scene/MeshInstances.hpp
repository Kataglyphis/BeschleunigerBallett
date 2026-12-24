#pragma once

#include <algorithm>
#include <cstddef>
#include <glm/glm.hpp>
#include <span>
#include <vulkan/vulkan.hpp>

namespace Kataglyphis {

// A place on the device: its matrix's top three rows, which mesh_instances.slang's InstanceRows reads.
inline constexpr std::size_t kInstanceRowsBytes = sizeof(vk::TransformMatrixKHR);
static_assert(kInstanceRowsBytes == 48);

// Whether a matrix turns a mesh's winding over (glTF 3.7.4).
[[nodiscard]] inline auto mirrorsWinding(const glm::mat4 &place) -> bool
{ return glm::determinant(glm::mat3(place)) < 0.0F; }

// The places that keep the winding first, each half in its order: a draw has one front face for all it draws.
inline void sortByWinding(std::span<glm::mat4> places)
{
    std::stable_partition(places.begin(), places.end(), [](const glm::mat4 &place) { return !mirrorsWinding(place); });
}

// The places a mesh is drawn at, before its model's matrix; none for a mesh drawn once, whose vertices lie in the model.
struct MeshInstances
{
    std::span<const glm::mat4> places;
    // How many of them keep the winding, the first ones.
    std::size_t kept = 0;
    // The first place's rows on the device, the others behind it.
    vk::DeviceAddress rows = 0;

    [[nodiscard]] auto rowsFrom(std::size_t place) const -> vk::DeviceAddress
    { return rows + (place * kInstanceRowsBytes); }
};

// Calls draw(first, count) for each run of places `sees` keeps, broken where the winding turns over at `kept`.
template<typename Sees, typename Draw>
void forEachVisibleRun(std::size_t places, std::size_t kept, Sees &&sees, Draw &&draw)
{
    std::size_t first = 0;
    for (std::size_t place = 0; place < places; ++place) {
        const bool seen = sees(place);
        if (first < place && (!seen || place == kept)) {
            draw(first, place - first);
            first = place;
        }
        if (!seen) { first = place + 1; }
    }
    if (first < places) { draw(first, places - first); }
}

}// namespace Kataglyphis
