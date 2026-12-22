// SPDX-License-Identifier: MIT
#ifndef ANT_INFRASTRUCTURE_LOG_LEVEL_HPP
#define ANT_INFRASTRUCTURE_LOG_LEVEL_HPP

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>

// A log's threshold policy: names, environment value and build default; each consumer owns its backend.
namespace antfrastructure::log_level {

enum class Level : std::uint8_t { Trace = 0, Debug = 1, Info = 2, Warning = 3, Error = 4, Off = 5 };

/// The lowercase name a level is written and parsed as: trace, debug, info, warning, error or off.
[[nodiscard]] inline auto name(Level level) noexcept -> std::string_view
{
    switch (level) {
    case Level::Trace:
        return "trace";
    case Level::Debug:
        return "debug";
    case Level::Info:
        return "info";
    case Level::Warning:
        return "warning";
    case Level::Error:
        return "error";
    case Level::Off:
        return "off";
    }
    return "off";
}

/// The level `text` names, ignoring case; nothing for any other text.
[[nodiscard]] inline auto parse(std::string_view text) noexcept -> std::optional<Level>
{
    for (const Level candidate :
      { Level::Trace, Level::Debug, Level::Info, Level::Warning, Level::Error, Level::Off }) {
        const std::string_view wanted = name(candidate);
        if (text.size() != wanted.size()) { continue; }
        bool same = true;
        for (std::size_t i = 0; i < text.size() && same; ++i) {
            same = std::tolower(static_cast<unsigned char>(text[i])) == static_cast<unsigned char>(wanted[i]);
        }
        if (same) { return candidate; }
    }
    return std::nullopt;
}

/// Warning in a release build, which drops debug and info, and Trace otherwise, which keeps every message.
[[nodiscard]] inline auto build_default(bool release_build) noexcept -> Level
{ return release_build ? Level::Warning : Level::Trace; }

/// The level a valid environment value names, else the build default; an unset or unparsable value is no override.
[[nodiscard]] inline auto from_environment(std::optional<std::string_view> value, bool release_build) noexcept -> Level
{
    if (value) {
        if (const auto parsed = parse(*value)) { return *parsed; }
    }
    return build_default(release_build);
}

/// The level as spdlog's `level_enum`, handed in as the template argument, so this header needs no spdlog.
template<typename SpdlogLevel> [[nodiscard]] constexpr auto to_spdlog(Level level) noexcept -> SpdlogLevel
{
    switch (level) {
    case Level::Trace:
        return SpdlogLevel::trace;
    case Level::Debug:
        return SpdlogLevel::debug;
    case Level::Info:
        return SpdlogLevel::info;
    case Level::Warning:
        return SpdlogLevel::warn;
    case Level::Error:
        return SpdlogLevel::err;
    case Level::Off:
        break;
    }
    return SpdlogLevel::off;
}

}// namespace antfrastructure::log_level

#endif
