module;

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "file_read.hpp"

export module kataglyphis.shared.util.file_reader;

// This project's names for the hub's file_read.hpp, whose guards shader_file_reader_fuzz_test found.
export namespace Kataglyphis::Shared {

inline bool isWindowsReservedDeviceName(const std::filesystem::path &file_location)
{ return antfrastructure::file_read::is_windows_reserved_device_name(file_location); }

inline bool isReadableRegularFile(const std::filesystem::path &file_location)
{ return antfrastructure::file_read::is_readable_regular_file(file_location); }

inline bool fileExists(const std::filesystem::path &file_location)
{ return antfrastructure::file_read::file_exists(file_location); }

// Text mode, every line ending in '\n': the shader and config parsers see the same text on every platform.
inline std::string readTextFile(const std::filesystem::path &file_location)
{
    if (!antfrastructure::file_read::is_readable_regular_file(file_location)) { return {}; }
    std::ifstream file_stream(file_location, std::ios::in);
    if (!file_stream.is_open()) { return {}; }
    std::string content;
    std::string line;
    while (std::getline(file_stream, line)) { content.append(line).append("\n"); }
    return content;
}

inline std::vector<char> readBinaryFile(const std::filesystem::path &file_location)
{
    std::optional<std::vector<char>> bytes = antfrastructure::file_read::read_bytes(file_location);
    if (!bytes) { return {}; }
    return std::move(*bytes);
}

inline std::string getBaseDir(const std::string &file_location)
{
    if (file_location.find_last_of("/\\") != std::string::npos) {
        return file_location.substr(0, file_location.find_last_of("/\\"));
    }
    return {};
}

}// namespace Kataglyphis::Shared
