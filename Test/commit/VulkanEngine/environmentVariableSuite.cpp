// The hub tests its environment.hpp on Linux alone; this runs the getenv_s half that every Windows lane builds.

#include <gtest/gtest.h>

#include <optional>
#include <string>

#include "ScopedEnvVar.hpp"
#include "shared/util/environment.hpp"

namespace {

using Kataglyphis::TestSupport::ScopedEnvVar;
namespace environment = antfrastructure::environment;

constexpr const char *kName = "KATAGLYPHIS_ENVIRONMENT_VARIABLE_SUITE_PROBE";

TEST(EnvironmentVariableUnit, AnUnsetVariableReadsAsNullopt)
{
    const ScopedEnvVar unset(kName, "");
    EXPECT_EQ(environment::variable(kName), std::nullopt);
    EXPECT_FALSE(environment::flag(kName));
}

TEST(EnvironmentVariableUnit, ASetVariableReadsBackWhole)
{
    // Long enough to need the second getenv_s call's buffer, with a space and a separator in it.
    const std::string value = "C:/some dir/with a long enough path;and=more " + std::string(300, 'x');
    const ScopedEnvVar set(kName, value);
    EXPECT_EQ(environment::variable(kName), value);
    EXPECT_TRUE(environment::flag(kName));
}

TEST(EnvironmentVariableUnit, AOneCharacterValueKeepsItsCharacter)
{
    const ScopedEnvVar set(kName, "1");
    EXPECT_EQ(environment::variable(kName), std::string("1"));
    EXPECT_TRUE(environment::flag(kName));
}

}// namespace
