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

// The yaw about up that turns the photo's sun under lightTowards; defined in SkyboxFaces.cpp.
auto photoSkyYaw(glm::vec3 photoSun, glm::vec3 lightTowards) -> float;

}// namespace Kataglyphis
