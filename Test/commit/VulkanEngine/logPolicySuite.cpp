// The levels a run logs at, with and without KATAGLYPHIS_LOG_LEVEL: the logger and the console.

#include <gtest/gtest.h>

#include <optional>
#include <string_view>

#include "app/LogPolicy.hpp"

using Kataglyphis::consoleLevel;
using Kataglyphis::loggerLevel;
namespace level = spdlog::level;

TEST(LogPolicyUnit, ReleaseWithoutAnOverrideKeepsWarnings)
{
    EXPECT_EQ(loggerLevel(std::nullopt, true), level::warn);
    EXPECT_EQ(consoleLevel(std::nullopt, true), level::warn);
}

TEST(LogPolicyUnit, DebugWithoutAnOverrideKeepsEverythingAndShowsInfoOnTheConsole)
{
    EXPECT_EQ(loggerLevel(std::nullopt, false), level::trace);
    EXPECT_EQ(consoleLevel(std::nullopt, false), level::info);
}

TEST(LogPolicyUnit, AValidOverrideSetsTheLoggerAndTheConsole)
{
    EXPECT_EQ(loggerLevel(std::string_view("DEBUG"), true), level::debug);
    EXPECT_EQ(consoleLevel(std::string_view("DEBUG"), true), level::debug);
    EXPECT_EQ(consoleLevel(std::string_view("error"), false), level::err);
}

TEST(LogPolicyUnit, AnUnparsableOverrideIsNoOverride)
{
    EXPECT_EQ(loggerLevel(std::string_view("nonsense"), false), level::trace);
    EXPECT_EQ(consoleLevel(std::string_view("nonsense"), false), level::info);
}
