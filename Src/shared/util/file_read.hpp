// SPDX-License-Identifier: MIT
#ifndef ANT_INFRASTRUCTURE_FILE_READ_HPP
#define ANT_INFRASTRUCTURE_FILE_READ_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

// Readers that neither throw nor hang: exceptions are off in every consumer, and a device opens but never ends.
namespace antfrastructure::file_read {

/// True for a last component Windows opens as a device: con, prn, aux, nul, com0-9, lpt0-9, by stem in any case.
inline auto is_windows_reserved_device_name(const std::filesystem::path &path) -> bool
{
    const auto &native = path.native();
    std::size_t start = 0;
    for (std::size_t i = 0; i < native.size(); ++i) {
        if (native[i] == '/' || native[i] == '\\') { start = i + 1; }
    }
    std::string stem;
    for (std::size_t i = start; i < native.size() && native[i] != '.'; ++i) {
        using Unit = std::make_unsigned_t<std::filesystem::path::value_type>;
        const auto code = static_cast<std::uint32_t>(static_cast<Unit>(native[i]));
        if (code > 0x7FU) { return false; }
        const auto ascii = static_cast<char>(code);
        stem.push_back(ascii >= 'A' && ascii <= 'Z' ? static_cast<char>(ascii - 'A' + 'a') : ascii);
    }
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) { stem.pop_back(); }
    static constexpr std::array<std::string_view, 4> kDevices{ "con", "prn", "aux", "nul" };
    for (const auto device : kDevices) {
        if (stem == device) { return true; }
    }
    return stem.size() == 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0) && stem[3] >= '0'
           && stem[3] <= '9';
}

/// True only for a regular file: a directory opens on POSIX, and a device opens and then blocks the read.
inline auto is_readable_regular_file(const std::filesystem::path &path) -> bool
{
#if defined(_WIN32)
    if (is_windows_reserved_device_name(path)) { return false; }
#endif
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

/// Whether anything is there; a path the OS refuses to query counts as absent, where exists() would throw.
inline auto file_exists(const std::filesystem::path &path) -> bool
{
#if defined(_WIN32)
    if (is_windows_reserved_device_name(path)) { return false; }
#endif
    std::error_code error;
    return std::filesystem::exists(path, error) && !error;
}

/// The file's exact bytes as text, CRLF kept; nothing for a missing file, a directory or a device.
inline auto read_text(const std::filesystem::path &path) -> std::optional<std::string>
{
    if (!is_readable_regular_file(path)) { return std::nullopt; }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) { return std::nullopt; }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) { return std::nullopt; }
    return text;
}

/// The file's bytes; nothing for a missing file, a directory or a device, and an empty vector for an empty file.
inline auto read_bytes(const std::filesystem::path &path) -> std::optional<std::vector<char>>
{
    if (!is_readable_regular_file(path)) { return std::nullopt; }
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) { return std::nullopt; }
    const std::streampos end = file.tellg();
    if (end < 0) { return std::nullopt; }
    std::vector<char> bytes(static_cast<std::size_t>(end));
    file.seekg(0);
    file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (file.gcount() != static_cast<std::streamsize>(bytes.size())) { return std::nullopt; }
    return bytes;
}

}// namespace antfrastructure::file_read

#endif
