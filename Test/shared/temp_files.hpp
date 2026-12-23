// SPDX-License-Identifier: MIT
#ifndef ANT_INFRASTRUCTURE_TEMP_FILES_HPP
#define ANT_INFRASTRUCTURE_TEMP_FILES_HPP

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// The files and folders a test needs for one scope, each under a name of its own in the temp directory.
namespace antfrastructure::temp_files {

/// A name in the temp directory that no other test on this host takes; empty where there is no such directory.
[[nodiscard]] inline auto fresh_path(const std::filesystem::path &stem, const std::filesystem::path &extension = {})
  -> std::filesystem::path
{
    std::error_code error;
    const auto temp = std::filesystem::temp_directory_path(error);
    if (error) { return {}; }
    std::random_device device;
    const auto number = (static_cast<std::uint64_t>(device()) << 32U) | device();
    auto name = stem;
    name += "-" + std::to_string(number);
    name += extension;
    return temp / name;
}

/// Writes exactly `contents`, line ends included, and makes the file's folders; whether all of it is there.
inline auto write_file(const std::filesystem::path &path, std::string_view contents) -> bool
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.close();
    return static_cast<bool>(out);
}

/// Makes an empty folder under a fresh name; empty when that fails.
[[nodiscard]] inline auto make_folder(const std::filesystem::path &stem) -> std::filesystem::path
{
    auto folder = fresh_path(stem);
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    return error ? std::filesystem::path() : folder;
}

/// Owns one path, which goes with everything in it at the end of the scope; a move hands it on.
class TempPath
{
  public:
    explicit TempPath(std::filesystem::path path) : path_(std::move(path)) {}
    TempPath(const TempPath &) = delete;
    auto operator=(const TempPath &) -> TempPath & = delete;
    TempPath(TempPath &&other) noexcept : path_(std::exchange(other.path_, {})) {}
    auto operator=(TempPath &&other) noexcept -> TempPath &
    {
        path_.swap(other.path_);
        return *this;
    }
    ~TempPath()
    {
        if (path_.empty()) { return; }
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] auto path() const -> const std::filesystem::path & { return path_; }

  private:
    std::filesystem::path path_;
};

/// A file with `contents` for one scope.
class TempFile : public TempPath
{
  public:
    TempFile(const std::filesystem::path &stem, const std::filesystem::path &extension, std::string_view contents)
      : TempPath(fresh_path(stem, extension))
    { write_file(path(), contents); }
};

/// An empty folder for one scope; path() is empty when it could not be made.
class TempFolder : public TempPath
{
  public:
    explicit TempFolder(const std::filesystem::path &stem) : TempPath(make_folder(stem)) {}
};

}// namespace antfrastructure::temp_files

#endif
