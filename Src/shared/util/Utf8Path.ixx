module;

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "utf8_path.hpp"

export module kataglyphis.shared.util.utf8_path;

// This project's names for the hub's utf8_path.hpp, exported so a TU that includes vulkan.hpp gets no <windows.h>.
export namespace Kataglyphis::Shared {

/// A path as the UTF-8 bytes OxidANT's bridge takes: a Windows std::string is ANSI, which Rust's from_utf8 rejects.
inline std::vector<std::uint8_t> utf8PathBytes(const std::filesystem::path &path)
{ return antfrastructure::utf8_paths::utf8_bytes(path); }

/// A path as UTF-8 text, for a log line about a path narrowPath() cannot name.
inline std::string utf8PathText(const std::filesystem::path &path)
{ return antfrastructure::utf8_paths::utf8_text(path); }

/// A path from the UTF-8 text GLFW hands over, which a narrow path would read in the Windows code page.
inline std::filesystem::path pathFromUtf8(std::string_view text)
{ return antfrastructure::utf8_paths::path_from_utf8(text); }

/// The narrow name the loaders take, the ANSI code page on Windows; none when that code page cannot hold the path.
inline std::optional<std::string> narrowPath(const std::filesystem::path &path)
{ return antfrastructure::utf8_paths::narrow_path(path); }

}// namespace Kataglyphis::Shared
