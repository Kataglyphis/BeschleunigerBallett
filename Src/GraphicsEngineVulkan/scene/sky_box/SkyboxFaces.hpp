#pragma once

#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace Kataglyphis {

// The skybox folder as OxidANT decoded it: six square sRGB RGBA8 faces back to back in upload order, or why not.
struct LoadedSkybox
{
    bool ok = false;
    uint32_t size = 0;
    std::vector<unsigned char> rgba8;
    std::string error;
    // The photo's sun as a unit direction in the cube's frame, when the faces show one.
    std::optional<glm::vec3> photoSun;
};

// Decodes the six faces in `dir` through OxidANT's skybox bridge; defined in SkyboxFaces.cpp.
auto loadSkyboxFaces(const std::filesystem::path &dir) -> LoadedSkybox;

// `dir` as UTF-8: GCC 16 lets no unit that includes CubemapFaces.hpp import utf8_path; defined in SkyboxFaces.cpp.
auto skyboxFolderText(const std::filesystem::path &dir) -> std::string;

// The yaw about up that turns the photo's sun under lightTowards; defined in SkyboxFaces.cpp.
auto photoSkyYaw(glm::vec3 photoSun, glm::vec3 lightTowards) -> float;

// The radiance of the ground a photo sky stands over, under this sunlight; defined in SkyboxFaces.cpp.
auto photoSkyGround(glm::vec3 lightTowards, glm::vec3 sunlight) -> glm::vec3;

}// namespace Kataglyphis
