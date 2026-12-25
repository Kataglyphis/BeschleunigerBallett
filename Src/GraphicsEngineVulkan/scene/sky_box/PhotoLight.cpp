// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "scene/sky_box/PhotoLight.hpp"

#include "oxidant_bridge/skybox.h"

namespace Kataglyphis {

namespace {
    namespace ox = kataglyphis::oxidant::skybox;
}// namespace

struct PhotoLight::Light
{ rust::Box<ox::PhotoLight> read; };

PhotoLight::PhotoLight() = default;
PhotoLight::PhotoLight(std::uint32_t size, std::span<const unsigned char> rgba8)
  : light(std::make_unique<Light>(ox::read_photo(size, rust::Slice<const std::uint8_t>(rgba8.data(), rgba8.size()))))
{}
PhotoLight::~PhotoLight() = default;
PhotoLight::PhotoLight(PhotoLight &&) noexcept = default;
PhotoLight &PhotoLight::operator=(PhotoLight &&) noexcept = default;

std::optional<glm::vec3> PhotoLight::sun() const
{
    if (!light) { return std::nullopt; }
    const ox::PhotoSun sun = light->read->sun();
    return sun.found ? std::optional(glm::vec3(sun.x, sun.y, sun.z)) : std::nullopt;
}

std::vector<float> PhotoLight::skyCells(glm::vec3 ground) const
{
    if (!light) { return {}; }
    const rust::Vec<float> cells = light->read->sky_cells({ ground.x, ground.y, ground.z });
    return { cells.data(), cells.data() + cells.size() };
}

}// namespace Kataglyphis
