#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/EnvironmentVariable.hpp"
#include "scene/TextureFit.hpp"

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

/// Six square sRGB RGBA8 faces back to back, each halved until it fits `limit` (maxImageDimensionCube).
struct FittedCubemap
{
    uint32_t size = 0;
    uint32_t halvings = 0;
    std::vector<unsigned char> texels;
};

inline auto fitCubemapFacesToLimit(std::span<const unsigned char *const, 6> faces, uint32_t size, uint32_t limit)
  -> FittedCubemap
{
    FittedCubemap cubemap;
    for (const unsigned char *face : faces) {
        const FittedRgba8 fitted = fitRgba8ToLimit(face, size, size, limit, true);
        cubemap.size = fitted.width;
        cubemap.halvings = fitted.halvings;
        cubemap.texels.insert(cubemap.texels.end(), fitted.texels.begin(), fitted.texels.end());
    }
    return cubemap;
}

// KATAGLYPHIS_SKYBOX_DIR names another folder of the six faces; empty or unset keeps the fetched sky.
inline auto skyboxDirectoryOverride() -> std::optional<std::filesystem::path>
{
    const std::optional<std::string> value = environmentVariable("KATAGLYPHIS_SKYBOX_DIR");
    if (!value.has_value() || value->empty()) { return std::nullopt; }
    return std::filesystem::path(*value);
}

}// namespace Kataglyphis
