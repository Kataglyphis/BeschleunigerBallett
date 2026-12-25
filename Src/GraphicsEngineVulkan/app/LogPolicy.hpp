#pragma once

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include "shared/util/log_level.hpp"
#include "spdlog/common.h"
#include "spdlog/sinks/basic_file_sink.h"

// The levels a run logs at, the hub's policy for the logger with a valid override for the console too, and its file.
namespace Kataglyphis {

/// The logger's threshold: the override, else a release build's warning or a debug build's trace.
[[nodiscard]] inline auto loggerLevel(std::optional<std::string_view> override, bool release)
  -> spdlog::level::level_enum
{
    namespace level = antfrastructure::log_level;
    return level::to_spdlog<spdlog::level::level_enum>(level::from_environment(override, release));
}

/// The console's threshold: a valid override, else info and above in a debug build and warnings in a release build.
[[nodiscard]] inline auto consoleLevel(std::optional<std::string_view> override, bool release)
  -> spdlog::level::level_enum
{
    namespace level = antfrastructure::log_level;
    if (override) {
        if (const auto parsed = level::parse(*override)) {
            return level::to_spdlog<spdlog::level::level_enum>(*parsed);
        }
    }
    return std::max(level::to_spdlog<spdlog::level::level_enum>(level::build_default(release)), spdlog::level::info);
}

/// The sink that starts `file` anew. It takes the native name, wide on Windows, so any user folder can hold the log.
[[nodiscard]] inline auto logFileSink(const std::filesystem::path &file) -> spdlog::sink_ptr
{ return std::make_shared<spdlog::sinks::basic_file_sink_mt>(file.native(), true); }

}// namespace Kataglyphis
