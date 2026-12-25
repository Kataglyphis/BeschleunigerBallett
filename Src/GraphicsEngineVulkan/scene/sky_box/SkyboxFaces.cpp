// SkyboxFaces.hpp, not CubemapFaces.hpp: GCC 16 mangles that header's vector-iterator == like utf8_path's.
#include "scene/sky_box/SkyboxFaces.hpp"

#include <cstdint>
#include <string>
#include <vector>

#include "oxidant_bridge/skybox.h"

import kataglyphis.shared.util.utf8_path;

namespace Kataglyphis {

auto loadSkyboxFaces(const std::filesystem::path &dir) -> LoadedSkybox
{
    const std::vector<std::uint8_t> path = Shared::utf8PathBytes(dir);
    const auto decoded =
      kataglyphis::oxidant::skybox::load_faces(rust::Slice<const std::uint8_t>(path.data(), path.size()));
    LoadedSkybox loaded;
    loaded.ok = decoded.ok;
    loaded.size = decoded.size;
    loaded.error = std::string(decoded.error);
    loaded.rgba8.assign(decoded.rgba8.begin(), decoded.rgba8.end());
    const auto sun = kataglyphis::oxidant::skybox::find_photo_sun(
      decoded.size, rust::Slice<const std::uint8_t>(decoded.rgba8.data(), decoded.rgba8.size()));
    if (sun.found) { loaded.photoSun = glm::vec3(sun.x, sun.y, sun.z); }
    return loaded;
}

auto skyboxFolderText(const std::filesystem::path &dir) -> std::string { return Shared::utf8PathText(dir); }

auto photoSkyYaw(glm::vec3 photoSun, glm::vec3 lightTowards) -> float
{
    const kataglyphis::oxidant::skybox::PhotoSun sun{ true, photoSun.x, photoSun.y, photoSun.z };
    return kataglyphis::oxidant::skybox::photo_sky_yaw(sun, lightTowards.x, lightTowards.y, lightTowards.z);
}

auto photoSkyGround(glm::vec3 lightTowards, glm::vec3 sunlight) -> glm::vec3
{
    const auto ground = kataglyphis::oxidant::skybox::photo_sky_ground(
      { lightTowards.x, lightTowards.y, lightTowards.z }, { sunlight.x, sunlight.y, sunlight.z });
    return { ground[0], ground[1], ground[2] };
}

}// namespace Kataglyphis
