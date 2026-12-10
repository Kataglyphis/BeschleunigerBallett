#pragma once

#include <algorithm>
#include <optional>
#include <string_view>

#include "shared/util/log_level.hpp"
#include "spdlog/common.h"

// The levels a run logs at: the hub's policy for the logger, and a valid override reaches the console too.
namespace Kataglyphis {

[[nodiscard]] inline auto spdlogLevel(antfrastructure::log_level::Level level) -> spdlog::level::level_enum
{
    switch (level) {
    case antfrastructure::log_level::Level::Trace:
        return spdlog::level::trace;
    case antfrastructure::log_level::Level::Debug:
        return spdlog::level::debug;
    case antfrastructure::log_level::Level::Info:
        return spdlog::level::info;
    case antfrastructure::log_level::Level::Warning:
        return spdlog::level::warn;
    case antfrastructure::log_level::Level::Error:
        return spdlog::level::err;
    case antfrastructure::log_level::Level::Off:
        return spdlog::level::off;
    }
    return spdlog::level::off;
}

/// The logger's threshold: the override, else a release build's warning or a debug build's trace.
[[nodiscard]] inline auto loggerLevel(std::optional<std::string_view> override, bool release)
  -> spdlog::level::level_enum
{ return spdlogLevel(antfrastructure::log_level::from_environment(override, release)); }

/// The console's threshold: a valid override, else info and above in a debug build and warnings in a release build.
[[nodiscard]] inline auto consoleLevel(std::optional<std::string_view> override, bool release)
  -> spdlog::level::level_enum
{
    if (override) {
        if (const auto parsed = antfrastructure::log_level::parse(*override)) { return spdlogLevel(*parsed); }
    }
    return std::max(spdlogLevel(antfrastructure::log_level::build_default(release)), spdlog::level::info);
}

}// namespace Kataglyphis
