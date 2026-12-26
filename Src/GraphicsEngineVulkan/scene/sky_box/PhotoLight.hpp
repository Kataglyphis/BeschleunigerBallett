#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <glm/glm.hpp>

namespace Kataglyphis {

// The light OxidANT reads in a photo's faces, once: the sun, and the rest of it for the path tracer to draw by.
class PhotoLight
{
  public:
    // Of no photo: no sun and no cells.
    PhotoLight();
    // Six square sRGB RGBA8 faces of size texels a side, back to back in upload order; short ones hold no light.
    PhotoLight(std::uint32_t size, std::span<const unsigned char> rgba8);
    ~PhotoLight();
    PhotoLight(const PhotoLight &) = delete;
    PhotoLight &operator=(const PhotoLight &) = delete;
    PhotoLight(PhotoLight &&) noexcept;
    PhotoLight &operator=(PhotoLight &&) noexcept;

    // The photo's sun as a unit direction in the cube's frame, when the faces show one.
    [[nodiscard]] std::optional<glm::vec3> sun() const;
    // sky_table.slang's cells over ground of this radiance, kSkyCellsFloats of them; empty without a bright part.
    [[nodiscard]] std::vector<float> skyCells(glm::vec3 ground) const;

  private:
    struct Light;
    std::unique_ptr<Light> light;
};

}// namespace Kataglyphis
