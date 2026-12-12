// A plain translation unit: bridge headers stay in .cpp files, and CubemapFaces.hpp declares this.
#include "scene/sky_box/CubemapFaces.hpp"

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
    return loaded;
}

}// namespace Kataglyphis
