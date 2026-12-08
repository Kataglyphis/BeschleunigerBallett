// Build integrity: every GPU test has one row in Test/parity-ledger.json, naming its OxidANT twin or the reason it has none.

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>

#include "BuildIntegrityScan.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

constexpr std::array<std::string_view, 3> kReasonKinds = { "gap: ", "Vulkan only: ", "C++ only: " };

// The ledger's rows, or std::nullopt when the file is missing or is not a JSON array.
std::optional<nlohmann::json> read_parity_ledger(const fs::path &ledger_path)
{
    const auto text = readFileText(ledger_path);
    if (!text) { return std::nullopt; }
    nlohmann::json ledger = nlohmann::json::parse(*text, nullptr, /*allow_exceptions=*/false);
    if (!ledger.is_array()) { return std::nullopt; }
    return ledger;
}

}// namespace

TEST(BuildIntegrity, EveryGpuTestHasOneParityRowAndNoStaleRow)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path ledger_path = repo_root / "Test" / "parity-ledger.json";
    const auto ledger = read_parity_ledger(ledger_path);
    ASSERT_TRUE(ledger.has_value()) << ledger_path.string() << " is missing or is not a JSON array";

    std::set<std::string> gpu_tests;
    for (const char *suite : { "GoldenRender", "Integration" }) {
        for (const std::string &name :
          collect_suite_test_names(repo_root / "Test" / "commit" / "VulkanEngine", suite)) {
            gpu_tests.insert(std::string(suite) + "." + name);
        }
    }
    ASSERT_GT(gpu_tests.size(), 0U) << "the scan found no GPU test: the directory is wrong";

    std::set<std::string> rows;
    for (const nlohmann::json &row : *ledger) {
        ASSERT_TRUE(row.is_object()) << "a parity-ledger entry is not an object";
        const std::string name = row.value("test", std::string{});
        EXPECT_TRUE(rows.insert(name).second) << name << " has a second row";
        EXPECT_EQ(gpu_tests.count(name), 1U) << name << " names no GPU test: a stale row";

        const bool has_twin = row.contains("twin");
        const bool has_reason = row.contains("reason");
        EXPECT_NE(has_twin, has_reason) << name << " needs exactly one of twin and reason";
        if (has_twin) {
            const std::string twin = row.value("twin", std::string{});
            EXPECT_NE(twin.find("::"), std::string::npos) << name << ": the twin is not path::fn";
        }
        if (has_reason) {
            const std::string reason = row.value("reason", std::string{});
            const bool known = std::any_of(kReasonKinds.begin(), kReasonKinds.end(), [&reason](std::string_view kind) {
                return reason.starts_with(kind);
            });
            EXPECT_TRUE(known) << name << ": the reason must start with gap:, Vulkan only: or C++ only:";
        }
    }
    for (const std::string &name : gpu_tests) { EXPECT_EQ(rows.count(name), 1U) << name << " has no parity row"; }
}

// The twins resolve only where OxidANT is checked out, which the Rust bridge's build needs; elsewhere this skips.
TEST(BuildIntegrity, EveryParityTwinNamesAnOxidantTest)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path crate = repo_root / "third_party" / "OxidANT" / "crates" / "webgpu_renderer";
    if (!fs::is_directory(crate / "tests")) { GTEST_SKIP() << "OxidANT is not checked out here"; }

    const auto ledger = read_parity_ledger(repo_root / "Test" / "parity-ledger.json");
    ASSERT_TRUE(ledger.has_value()) << "the parity ledger is missing or is not a JSON array";

    for (const nlohmann::json &row : *ledger) {
        if (!row.contains("twin")) { continue; }
        const std::string name = row.value("test", std::string{});
        const std::string twin = row.value("twin", std::string{});
        const std::size_t separator = twin.find("::");
        // The row test above reports a twin without "::".
        if (separator == std::string::npos) { continue; }
        const std::string file = twin.substr(0, separator);
        const std::regex definition("\\bfn\\s+" + twin.substr(separator + 2) + "\\b");
        bool found = false;
        for (const fs::path &candidate : { crate / file, crate / "tests" / file }) {
            const auto body = readFileText(candidate);
            if (body && std::regex_search(*body, definition)) {
                found = true;
                break;
            }
        }
        EXPECT_TRUE(found) << name << ": " << twin << " names no test fn in OxidANT";
    }
}
