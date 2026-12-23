#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "scene/TextureFit.hpp"
#include "scene/sky_box/SkyboxFaces.hpp"
#include "shared/util/environment.hpp"

namespace Kataglyphis {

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
    const std::optional<std::string> value = antfrastructure::environment::variable("KATAGLYPHIS_SKYBOX_DIR");
    if (!value.has_value() || value->empty()) { return std::nullopt; }
    return std::filesystem::path(*value);
}

}// namespace Kataglyphis
