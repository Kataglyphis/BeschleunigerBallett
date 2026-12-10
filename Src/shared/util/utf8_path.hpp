// SPDX-License-Identifier: MIT
#ifndef ANT_INFRASTRUCTURE_UTF8_PATH_HPP
#define ANT_INFRASTRUCTURE_UTF8_PATH_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace antfrastructure::utf8_paths {

/// A path as UTF-8 text, for a log line, GLib or Rust; on Windows path::string() is the ANSI code page instead.
inline auto utf8_text(const std::filesystem::path &path) -> std::string
{
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

/// The same with forward slashes, as a URI or a GStreamer property wants it.
inline auto generic_utf8_text(const std::filesystem::path &path) -> std::string
{
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

/// A path as UTF-8 bytes, for a byte-slice API such as a Rust bridge.
inline auto utf8_bytes(const std::filesystem::path &path) -> std::vector<std::uint8_t>
{
    const auto text = path.u8string();
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size());
    for (const auto unit : text) { bytes.push_back(static_cast<std::uint8_t>(unit)); }
    return bytes;
}

/// The narrow name a char-only API opens, the ANSI code page on Windows; none when that code page cannot hold it.
inline auto narrow_path(const std::filesystem::path &path) -> std::optional<std::string>
{
#if defined(_WIN32)
    const std::wstring &wide = path.native();
    if (wide.empty()) { return std::string(); }
    // As the STL converts: no best-fit stand-ins, which would name another file; UTF-8 takes neither flag nor default.
    const bool utf8 = ::GetACP() == CP_UTF8;
    const auto flags = static_cast<DWORD>(utf8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS);
    BOOL lost = FALSE;
    BOOL *const lost_out = utf8 ? nullptr : &lost;
    const int wide_length = static_cast<int>(wide.size());
    const int length = ::WideCharToMultiByte(CP_ACP, flags, wide.data(), wide_length, nullptr, 0, nullptr, lost_out);
    if (length <= 0 || lost != FALSE) { return std::nullopt; }
    std::string narrow(static_cast<std::size_t>(length), '\0');
    if (::WideCharToMultiByte(CP_ACP, flags, wide.data(), wide_length, narrow.data(), length, nullptr, lost_out)
          != length
        || lost != FALSE) {
        return std::nullopt;
    }
    return narrow;
#else
    return path.string();
#endif
}

}// namespace antfrastructure::utf8_paths

#endif
