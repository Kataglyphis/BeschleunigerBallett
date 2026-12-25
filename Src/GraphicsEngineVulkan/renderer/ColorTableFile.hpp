#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Kataglyphis {

// A `.cube` file as OxidANT read it: `size` colours a side, RGBA floats with red running fastest, or why not.
struct LoadedColorTable
{
    bool ok = false;
    uint32_t size = 0;
    std::vector<float> texels;
    std::string error;
};

// Reads `file` through OxidANT's colour table bridge; defined in ColorTableFile.cpp.
auto loadColorTableFile(const std::filesystem::path &file) -> LoadedColorTable;

// KATAGLYPHIS_COLOR_LUT names the file whose colours grade the picture; empty or unset grades nothing.
auto colorTableRequest() -> std::optional<std::filesystem::path>;

}// namespace Kataglyphis
