#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#include "install_paths.hpp"

// BeschleunigerBallett's values for the hub's install_paths.hpp; a plain header, so a non-module TU can include it.
namespace Kataglyphis::Shared {

inline constexpr std::string_view kApplicationDirectoryName = "BeschleunigerBallett";
inline constexpr std::string_view kInstallMarker = "Resources";

using antfrastructure::install_paths::UserDirectoryEnvironment;
using antfrastructure::install_paths::UserDirectoryKind;

inline auto installRootsFromExecutable(const std::optional<std::filesystem::path> &executableDir)
  -> std::vector<std::filesystem::path>
{ return antfrastructure::install_paths::install_roots_from_executable(executableDir, kInstallMarker); }

inline auto perUserDirectory(UserDirectoryKind kind, const UserDirectoryEnvironment &environment, bool windows)
  -> std::optional<std::filesystem::path>
{ return antfrastructure::install_paths::per_user_directory(kind, environment, windows, kApplicationDirectoryName); }

inline auto userDirectory(UserDirectoryKind kind) -> std::optional<std::filesystem::path>
{ return antfrastructure::install_paths::user_directory(kind, kApplicationDirectoryName); }

}// namespace Kataglyphis::Shared
