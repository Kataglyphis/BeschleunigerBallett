#include "renderer/ColorTableFile.hpp"

#include <cstdint>
#include <string>
#include <vector>

#include "oxidant_bridge/color_lut.h"
#include "shared/util/environment.hpp"

import kataglyphis.shared.util.utf8_path;

namespace Kataglyphis {

auto loadColorTableFile(const std::filesystem::path &file) -> LoadedColorTable
{
    const std::vector<std::uint8_t> path = Shared::utf8PathBytes(file);
    const auto read =
      kataglyphis::oxidant::color_lut::load_color_table(rust::Slice<const std::uint8_t>(path.data(), path.size()));
    LoadedColorTable loaded;
    loaded.ok = read.ok;
    loaded.size = read.size;
    loaded.error = std::string(read.error);
    loaded.texels.assign(read.texels.begin(), read.texels.end());
    return loaded;
}

auto colorTableRequest() -> std::optional<std::filesystem::path>
{
    const std::optional<std::string> value = antfrastructure::environment::variable("KATAGLYPHIS_COLOR_LUT");
    if (!value.has_value() || value->empty()) { return std::nullopt; }
    return std::filesystem::path(*value);
}

}// namespace Kataglyphis
