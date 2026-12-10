// SPDX-License-Identifier: MIT
#ifndef ANT_INFRASTRUCTURE_INSTALL_PATHS_HPP
#define ANT_INFRASTRUCTURE_INSTALL_PATHS_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace antfrastructure::install_paths {

/// The running program's own file, or nothing where the platform cannot name it.
inline auto executable_path() -> std::optional<std::filesystem::path>
{
#if defined(_WIN32)
    std::wstring buffer(MAX_PATH, L'\0');
    while (buffer.size() <= 32768) {
        const DWORD length = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) { return std::nullopt; }
        if (length < buffer.size()) {
            buffer.resize(length);
            return std::filesystem::path(buffer);
        }
        buffer.resize(buffer.size() * 2);
    }
    return std::nullopt;
#elif defined(__linux__)
    std::error_code error;
    std::filesystem::path executable = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error || executable.empty()) { return std::nullopt; }
    return executable;
#else
    return std::nullopt;
#endif
}

/// The folder of the running program's file; a Linux package starts it, or its bundled loader, in `lib/<name>/`.
inline auto executable_directory() -> std::optional<std::filesystem::path>
{
    const auto executable = executable_path();
    if (!executable.has_value()) { return std::nullopt; }
    return executable->parent_path();
}

/// `bin/..` for every package, the program's own folder for a flat copy, `lib/<name>/../..` for a Linux bundle.
inline auto executable_root_candidates(const std::filesystem::path &executable_dir)
  -> std::vector<std::filesystem::path>
{
    const std::filesystem::path parent = executable_dir.parent_path();
    return { parent, executable_dir, parent.parent_path() };
}

inline auto is_existing_directory(const std::filesystem::path &path) -> bool
{
    std::error_code error;
    return std::filesystem::is_directory(path, error) && !error;
}

/// The install roots beside the executable, nearest first; only a root holding `marker` (a folder) counts.
inline auto install_roots_from_executable(const std::optional<std::filesystem::path> &executable_dir,
  const std::filesystem::path &marker) -> std::vector<std::filesystem::path>
{
    std::vector<std::filesystem::path> roots;
    if (!executable_dir.has_value() || executable_dir->empty()) { return roots; }
    for (const std::filesystem::path &candidate : executable_root_candidates(*executable_dir)) {
        if (!candidate.empty() && is_existing_directory(candidate / marker)) { roots.push_back(candidate); }
    }
    return roots;
}

/// The installed tree beside the executable comes first; the working directory's roots only find a source tree.
inline auto ordered_search_roots(const std::vector<std::filesystem::path> &executable_roots,
  const std::vector<std::filesystem::path> &working_directory_roots) -> std::vector<std::filesystem::path>
{
    std::vector<std::filesystem::path> roots = executable_roots;
    roots.insert(roots.end(), working_directory_roots.begin(), working_directory_roots.end());
    return roots;
}

/// The first root under which `relative` exists; a ".." in it is refused, so a fragment cannot leave the tree.
inline auto resolve_under_roots(const std::vector<std::filesystem::path> &roots, const std::filesystem::path &relative)
  -> std::optional<std::filesystem::path>
{
    for (const auto &part : relative) {
        if (part == "..") { return std::nullopt; }
    }
    for (const std::filesystem::path &root : roots) {
        std::error_code error;
        const std::filesystem::path candidate = root / relative;
        if (std::filesystem::exists(candidate, error) && !error) { return candidate; }
    }
    return std::nullopt;
}

enum class UserDirectoryKind { Cache, Logs };

/// The variables the per-user directories derive from; a test fills it by hand.
struct UserDirectoryEnvironment
{
    std::optional<std::filesystem::path> local_app_data;
    std::optional<std::filesystem::path> xdg_cache_home;
    std::optional<std::filesystem::path> xdg_state_home;
    std::optional<std::filesystem::path> home;
};

// The XDG spec calls a relative value invalid, so it falls through to the default under HOME.
inline auto absolute_or_nothing(const std::optional<std::filesystem::path> &value)
  -> std::optional<std::filesystem::path>
{
    if (!value.has_value() || value->empty() || !value->is_absolute()) { return std::nullopt; }
    return value;
}

/// `%LOCALAPPDATA%\<app>\cache|logs` on Windows; `$XDG_CACHE_HOME/<app>` and `$XDG_STATE_HOME/<app>` elsewhere.
inline auto per_user_directory(UserDirectoryKind kind,
  const UserDirectoryEnvironment &environment,
  bool windows,
  std::string_view app_name) -> std::optional<std::filesystem::path>
{
    const std::filesystem::path app{ std::string(app_name) };
    if (app.empty()) { return std::nullopt; }
    if (windows) {
        const auto base = absolute_or_nothing(environment.local_app_data);
        if (!base.has_value()) { return std::nullopt; }
        return *base / app / (kind == UserDirectoryKind::Cache ? "cache" : "logs");
    }
    const auto xdg =
      absolute_or_nothing(kind == UserDirectoryKind::Cache ? environment.xdg_cache_home : environment.xdg_state_home);
    if (xdg.has_value()) { return *xdg / app; }
    const auto home = absolute_or_nothing(environment.home);
    if (!home.has_value()) { return std::nullopt; }
    return kind == UserDirectoryKind::Cache ? *home / ".cache" / app : *home / ".local" / "state" / app;
}

/// An environment variable as a path; unset is nothing, set-but-empty is an empty path.
inline auto environment_path(std::string_view name) -> std::optional<std::filesystem::path>
{
#if defined(_WIN32)
    // clang-cl -Werror rejects the deprecated _wgetenv, and a user name outside the ANSI code page needs the wide call.
    const std::wstring variable(name.begin(), name.end());
    ::SetLastError(ERROR_SUCCESS);
    const DWORD size = ::GetEnvironmentVariableW(variable.c_str(), nullptr, 0);
    if (size == 0) {
        if (::GetLastError() == ERROR_ENVVAR_NOT_FOUND) { return std::nullopt; }
        return std::filesystem::path{};
    }
    std::wstring value(size, L'\0');
    const DWORD written = ::GetEnvironmentVariableW(variable.c_str(), value.data(), size);
    if (written >= size) { return std::nullopt; }
    value.resize(written);
    return std::filesystem::path{ value };
#else
    const std::string variable(name);
    const char *value = std::getenv(variable.c_str());
    if (value == nullptr) { return std::nullopt; }
    return std::filesystem::path(value);
#endif
}

inline auto current_user_directory_environment() -> UserDirectoryEnvironment
{
    return UserDirectoryEnvironment{ environment_path("LOCALAPPDATA"),
        environment_path("XDG_CACHE_HOME"),
        environment_path("XDG_STATE_HOME"),
        environment_path("HOME") };
}

/// The per-user cache or log directory of `app_name` on this platform, from the process environment.
inline auto user_directory(UserDirectoryKind kind, std::string_view app_name) -> std::optional<std::filesystem::path>
{
#if defined(_WIN32)
    constexpr bool windows = true;
#else
    constexpr bool windows = false;
#endif
    return per_user_directory(kind, current_user_directory_environment(), windows, app_name);
}

}// namespace antfrastructure::install_paths

#endif
