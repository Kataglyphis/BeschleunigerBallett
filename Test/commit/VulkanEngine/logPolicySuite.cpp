// The levels a run logs at, with and without KATAGLYPHIS_LOG_LEVEL: the logger and the console; and the log file.

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"
#include "app/LogPolicy.hpp"
#include "spdlog/logger.h"

using Kataglyphis::consoleLevel;
using Kataglyphis::logFileSink;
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

// The sink opened the file by its narrow name, which ended the start of an account whose folder has none.
TEST(LogPolicyUnit, TheLogFileOpensInAFolderTheCodePageCannotHold)
{
    const Kataglyphis::TestSupport::ScopedTempDir dir(std::filesystem::path(u8"log-\U0001F600"));
    ASSERT_FALSE(dir.path().empty()) << "could not create a temp folder";
    const std::filesystem::path file = dir.path() / "run.log";
    {
        spdlog::logger logger("log-policy", logFileSink(file));
        logger.info("the line that must arrive");
    }
    const std::string text = Kataglyphis::TestSupport::readFileText(file).value_or("");
    EXPECT_NE(text.find("the line that must arrive"), std::string::npos) << text;
}
