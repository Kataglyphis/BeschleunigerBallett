#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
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

// draw(first, count, level) for each run of places of one level (none: out of sight), broken at `kept` by the winding.
template<typename LevelOf, typename Draw>
void forEachVisibleRun(std::size_t places, std::size_t kept, LevelOf &&levelOf, Draw &&draw)
{
    std::size_t first = 0;
    std::optional<std::uint32_t> drawn;
    for (std::size_t place = 0; place < places; ++place) {
        const std::optional<std::uint32_t> level = levelOf(place);
        if (drawn.has_value() && (level != drawn || place == kept)) {
            draw(first, place - first, *drawn);
            drawn.reset();
        }
        if (!drawn.has_value()) {
            first = place;
            drawn = level;
        }
    }
    if (drawn.has_value()) { draw(first, places - first, *drawn); }
}

}// namespace Kataglyphis
