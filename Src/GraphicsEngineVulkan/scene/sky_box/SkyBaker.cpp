// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "scene/sky_box/SkyBaker.hpp"

#include <array>
#include <vector>

#include "oxidant_bridge/atmosphere.h"

namespace Kataglyphis {

namespace {
    namespace ox = kataglyphis::oxidant::atmosphere;

    glm::vec3 toVec3(const std::array<float, 3> &value) { return { value[0], value[1], value[2] }; }
    std::array<float, 3> toArray(const glm::vec3 &value) { return { value.x, value.y, value.z }; }
}// namespace

struct SkyBaker::Baker
{ rust::Box<ox::SkyBaker> state = ox::new_sky_baker(); };

SkyBaker::SkyBaker() : baker(std::make_unique<Baker>()) {}
SkyBaker::~SkyBaker() = default;
SkyBaker::SkyBaker(SkyBaker &&) noexcept = default;
SkyBaker &SkyBaker::operator=(SkyBaker &&) noexcept = default;

bool SkyBaker::follow(const SkyInputs &inputs)
{
    return baker->state->follow(
      ox::SkyInputs{ .haze = inputs.haze, .towards_sun = toArray(inputs.towardsSun), .light = toArray(inputs.light) });
}

glm::vec3 SkyBaker::sunlight() const { return toVec3(baker->state->light().sunlight); }

CloudAmbient SkyBaker::ambient() const
{
    const ox::SkyLight light = baker->state->light();
    return { .top = toVec3(light.above), .bottom = toVec3(light.below) };
}

FarAir SkyBaker::farAir(float distance) const
{
    const ox::FarAir air = baker->state->far_air(distance);
    return { .takes = toVec3(air.takes),
        .molecules = toVec3(air.molecules),
        .haze = toVec3(air.haze),
        .glow = toVec3(air.glow) };
}

std::span<const float> SkyBaker::texels() const
{
    const rust::Slice<const float> texels = baker->state->texels();
    return { texels.data(), texels.size() };
}

std::vector<float> SkyBaker::skyCells() const
{
    const rust::Vec<float> cells = baker->state->sky_cells();
    return { cells.data(), cells.data() + cells.size() };
}

glm::vec3 SkyBaker::radiance(glm::vec3 dir, glm::vec3 towardsSun) const
{ return toVec3(baker->state->radiance(toArray(dir), toArray(towardsSun))); }

}// namespace Kataglyphis
