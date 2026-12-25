#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "file_read.hpp"

// How the IBL bake's and the pipeline cache reach the disk and come back.
namespace Kataglyphis::Shared {

/// The file's bytes; nothing for a missing or unreadable file, and none for one over `limit` bytes, which is not read.
[[nodiscard]] inline auto readCacheFile(const std::filesystem::path &file, std::uintmax_t limit)
  -> std::optional<std::vector<char>>
{
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(file, error);
    if (error || size > limit) { return std::nullopt; }
    return antfrastructure::file_read::read_bytes(file);
}

/// The process, the thread and the clock: two processes writing one file never share a temporary one.
[[nodiscard]] inline auto temporaryFileSuffix() -> std::string
{
#ifdef _WIN32
    const auto process = static_cast<long long>(_getpid());
#else
    const auto process = static_cast<long long>(getpid());
#endif
    const std::size_t thread = std::hash<std::thread::id>{}(std::this_thread::get_id());
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    return ".tmp-" + std::to_string(process) + "-" + std::to_string(thread) + "-" + std::to_string(now);
}

/// Writes a temporary file and renames it over `file`, so a crash leaves the old one whole; why it failed, else empty.
[[nodiscard]] inline auto writeCacheFile(const std::filesystem::path &file, std::span<const std::byte> bytes)
  -> std::string
{
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    if (error) { return "cannot create its folder: " + error.message(); }

    std::filesystem::path temporary = file;
    temporary += temporaryFileSuffix();
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    std::string failure = "cannot write its temporary file";
    if (out) {
        std::filesystem::rename(temporary, file, error);
        if (!error) { return {}; }
        failure = "cannot rename its temporary file: " + error.message();
    }
    std::filesystem::remove(temporary, error);
    return failure;
}

}// namespace Kataglyphis::Shared
