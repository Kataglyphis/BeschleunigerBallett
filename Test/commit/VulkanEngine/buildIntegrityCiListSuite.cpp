// Build integrity: the runners pass the exit code on, and every benchmark has a perf baseline row.

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "BuildIntegrityScan.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

// Benchmark names, as "<name>/<n>" per chained ->Arg(<n>) like Google Benchmark's run names; zero found fails the gate.
std::vector<std::string> parse_declared_perf_benchmarks(const fs::path &source_path)
{
    std::vector<std::string> names;
    const auto lines = readFileLines(source_path);
    if (!lines) { return names; }

    static const std::string kMacro = "BENCHMARK(";
    for (const auto &line : *lines) {
        const std::size_t pos = line.find(kMacro);
        if (pos == std::string::npos) { continue; }

        const std::size_t name_start = pos + kMacro.size();
        std::size_t name_end = name_start;
        while (name_end < line.size() && is_identifier_char(line[name_end])) { ++name_end; }
        if (name_end == name_start) { continue; }
        const std::string benchmark_name = line.substr(name_start, name_end - name_start);

        std::vector<std::string> args;
        static const std::string kArgMacro = "->Arg(";
        std::size_t arg_pos = name_end;
        while ((arg_pos = line.find(kArgMacro, arg_pos)) != std::string::npos) {
            const std::size_t digits_start = arg_pos + kArgMacro.size();
            std::size_t digits_end = digits_start;
            while (digits_end < line.size() && std::isdigit(static_cast<unsigned char>(line[digits_end])) != 0) {
                ++digits_end;
            }
            if (digits_end > digits_start) { args.push_back(line.substr(digits_start, digits_end - digits_start)); }
            arg_pos = digits_end;
        }

        if (args.empty()) {
            names.push_back(benchmark_name);
        } else {
            for (const auto &arg : args) { names.push_back(benchmark_name + "/" + arg); }
        }
    }
    return names;
}

// benchmarks[].name from a Google Benchmark JSON baseline; no-throw parse, since exceptions are disabled.
std::optional<std::vector<std::string>> parse_perf_baseline_names(const fs::path &baseline_path)
{
    std::ifstream file(baseline_path);
    if (!file) { return std::nullopt; }

    nlohmann::json doc = nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
    if (doc.is_discarded() || !doc.is_object()) { return std::nullopt; }

    const auto benchmarks_it = doc.find("benchmarks");
    if (benchmarks_it == doc.end() || !benchmarks_it->is_array()) { return std::nullopt; }

    std::vector<std::string> names;
    for (const auto &entry : *benchmarks_it) {
        if (!entry.is_object()) { continue; }
        const auto name_it = entry.find("name");
        if (name_it == entry.end() || !name_it->is_string()) { continue; }
        names.push_back(name_it->get<std::string>());
    }
    return names;
}

}// namespace

// Source-shape gate: each Invoke-ClangCl*.ps1 must `exit` with a variable, or a failed run reads as a clean quit.
TEST(BuildIntegrity, EveryHostRunnerPropagatesTheApplicationExitCode)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path scripts_dir = repo_root / "scripts" / "windows";
    ASSERT_TRUE(sourceExists(scripts_dir)) << "could not locate " << scripts_dir.string();

    std::vector<fs::path> runner_scripts;
    for (const auto &entry : fs::directory_iterator(scripts_dir)) {
        if (!entry.is_regular_file()) { continue; }
        const fs::path &candidate = entry.path();
        if (candidate.extension() == ".ps1" && candidate.filename().string().rfind("Invoke-ClangCl", 0) == 0) {
            runner_scripts.push_back(candidate);
        }
    }
    ASSERT_FALSE(runner_scripts.empty()) << "found zero Invoke-ClangCl*.ps1 helpers under " << scripts_dir.string()
                                         << " - the naming convention may have changed";

    static const std::regex kExitVariableLine(R"(^\s*exit\s+\$[A-Za-z_][A-Za-z0-9_:]*\s*$)");

    std::vector<std::string> missing_exit;
    for (const auto &script_path : runner_scripts) {
        const auto lines = readFileLines(script_path);
        if (!lines) {
            missing_exit.push_back(script_path.filename().string() + " (could not open)");
            continue;
        }

        bool found = false;
        for (const auto &line : *lines) {
            if (std::regex_match(line, kExitVariableLine)) {
                found = true;
                break;
            }
        }
        if (!found) { missing_exit.push_back(script_path.filename().string()); }
    }

    EXPECT_TRUE(missing_exit.empty())
      << missing_exit.size()
      << " Invoke-ClangCl*.ps1 helper(s) have no top-level 'exit $<variable>' line, so a failing launch inside "
         "them can silently report success to the caller: "
      << joinViolations(missing_exit);
}

// Compare-PerfBaseline.ps1 ignores one-sided entries, so a benchmark without a baseline row is silently never compared.
TEST(BuildIntegrity, PerfBaselineCoversEveryRegisteredBenchmark)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const std::vector<std::string> declared_benchmarks =
      parse_declared_perf_benchmarks(repo_root / "Test" / "perf" / "perfSuite.cpp");
    ASSERT_FALSE(declared_benchmarks.empty())
      << "parsed zero BENCHMARK(...) declarations out of Test/perf/perfSuite.cpp - the anchor text "
         "('BENCHMARK(') may have changed";
    const std::set<std::string> declared_set(declared_benchmarks.begin(), declared_benchmarks.end());

    const fs::path baseline_path = repo_root / "Test" / "perf" / "baselines" / "win-9070xt-32core.json";
    const auto baseline_names_opt = parse_perf_baseline_names(baseline_path);
    ASSERT_TRUE(baseline_names_opt.has_value())
      << "could not parse " << baseline_path.string() << " as Google Benchmark JSON";
    const std::vector<std::string> &baseline_names = *baseline_names_opt;
    ASSERT_FALSE(baseline_names.empty()) << "parsed zero benchmarks[] rows out of " << baseline_path.string()
                                         << " - is the file empty or malformed?";
    const std::set<std::string> baseline_set(baseline_names.begin(), baseline_names.end());

    static const char *const kRefreshHint =
      "see Compare-PerfBaseline.ps1's header for the refresh procedure (run the suite, eyeball the result, copy "
      "the JSON over by hand - there is deliberately no capture mode)";

    std::vector<std::string> missing_from_baseline;
    for (const auto &name : declared_benchmarks) {
        if (!baseline_set.contains(name)) { missing_from_baseline.push_back(name); }
    }
    EXPECT_TRUE(missing_from_baseline.empty())
      << missing_from_baseline.size() << " benchmark(s) registered in Test/perf/perfSuite.cpp have no row in "
      << baseline_path.string() << ", so Compare-PerfBaseline.ps1 silently never compares them (" << kRefreshHint
      << "): " << joinViolations(missing_from_baseline);

    std::vector<std::string> dead_baseline_rows;
    for (const auto &name : baseline_names) {
        if (!declared_set.contains(name)) { dead_baseline_rows.push_back(name); }
    }
    EXPECT_TRUE(dead_baseline_rows.empty())
      << dead_baseline_rows.size() << " row(s) in " << baseline_path.string()
      << " do not correspond to any BENCHMARK(...) currently registered in Test/perf/perfSuite.cpp (renamed or "
         "removed? "
      << kRefreshHint << "): " << joinViolations(dead_baseline_rows);
}

// Run names per BENCHMARK: the bare NAME, or "NAME/N" per ->Arg(N); other chained calls leave the name alone.
std::vector<std::string> parse_registered_benchmark_names(const std::string &perf_suite_text)
{
    static const std::regex kRegistration(R"(BENCHMARK\(\s*([A-Za-z_]\w*)\s*\)((?:\s*->\s*\w+\([^)]*\))*)\s*;)");
    static const std::regex kArg(R"(->\s*Arg\(\s*(\d+)\s*\))");

    std::vector<std::string> names;
    for (auto match = std::sregex_iterator(perf_suite_text.begin(), perf_suite_text.end(), kRegistration),
              match_end = std::sregex_iterator();
      match != match_end;
      ++match) {
        const std::string benchmark_name = (*match)[1].str();
        const std::string chain = (*match)[2].str();

        std::vector<std::string> args;
        for (auto arg_match = std::sregex_iterator(chain.begin(), chain.end(), kArg), arg_end = std::sregex_iterator();
          arg_match != arg_end;
          ++arg_match) {
            args.push_back((*arg_match)[1].str());
        }

        if (args.empty()) {
            names.push_back(benchmark_name);
        } else {
            for (const auto &arg : args) { names.push_back(benchmark_name + "/" + arg); }
        }
    }
    return names;
}

// The baseline must cover every registered run name, since Compare-PerfBaseline.ps1 never fails on a missing one.
TEST(BuildIntegrity, EveryRegisteredBenchmarkHasAPerfBaselineRow)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path perf_suite_path = repo_root / "Test" / "perf" / "perfSuite.cpp";
    const auto perf_suite_text = readFileText(perf_suite_path);
    ASSERT_TRUE(perf_suite_text.has_value()) << "missing " << perf_suite_path.string();

    const fs::path baseline_path = repo_root / "Test" / "perf" / "baselines" / "win-9070xt-32core.json";
    const auto baseline_text = readFileText(baseline_path);
    ASSERT_TRUE(baseline_text.has_value()) << "missing " << baseline_path.string();

    const nlohmann::json baseline_doc = nlohmann::json::parse(*baseline_text, nullptr, /*allow_exceptions=*/false);
    ASSERT_FALSE(baseline_doc.is_discarded()) << baseline_path.string() << " is not valid JSON";
    ASSERT_TRUE(baseline_doc.contains("benchmarks") && baseline_doc["benchmarks"].is_array())
      << baseline_path.string() << " has no \"benchmarks\" array";

    std::set<std::string> baseline_names;
    for (const auto &entry : baseline_doc["benchmarks"]) {
        ASSERT_TRUE(entry.contains("name") && entry["name"].is_string())
          << baseline_path.string() << " has a benchmarks[] entry with no string \"name\"";
        baseline_names.insert(entry["name"].get<std::string>());
    }

    const std::vector<std::string> registered = parse_registered_benchmark_names(*perf_suite_text);
    ASSERT_FALSE(registered.empty()) << "found no BENCHMARK(...) registrations in " << perf_suite_path.string();
    const std::set<std::string> registered_names(registered.begin(), registered.end());

    std::vector<std::string> missing;
    for (const auto &name : registered_names) {
        if (!baseline_names.contains(name)) { missing.push_back(name); }
    }
    std::vector<std::string> stale;
    for (const auto &name : baseline_names) {
        if (!registered_names.contains(name)) { stale.push_back(name); }
    }

    EXPECT_TRUE(missing.empty()) << perf_suite_path.string() << " registers benchmark(s) with no row in "
                                 << baseline_path.string() << ":" << joinViolations(missing);
    EXPECT_TRUE(stale.empty()) << baseline_path.string()
                               << " has benchmarks[] row(s) for benchmark(s) no longer registered in "
                               << perf_suite_path.string() << " - delete the stale row(s):" << joinViolations(stale);
}

namespace {

// The target name of Test/fuzz/CMakeLists.txt's kataglyphis_add_fuzz_suite(<name> ...), which gersemi may wrap; empty when gone.
std::string parse_fuzz_suite_target(const fs::path &cmake_path)
{
    const auto lines = readFileLines(cmake_path);
    if (!lines) { return {}; }
    std::string text;
    for (const auto &line : *lines) { text += line + "\n"; }
    static const std::regex kCall(R"(kataglyphis_add_fuzz_suite\(\s*(\w+))");
    std::smatch match;
    return std::regex_search(text, match, kCall) ? match[1].str() : std::string{};
}

// "<Suite>.<Name>" of every TEST and FUZZ_TEST in Test/fuzz/*.cpp, as ctest names them.
std::vector<std::string> parse_fuzz_suite_test_names(const fs::path &fuzz_dir)
{
    std::vector<std::string> names;
    static const std::regex kTest(R"((?:FUZZ_TEST|TEST)\(\s*(\w+)\s*,\s*(\w+)\s*\))");
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(fuzz_dir, error)) {
        if (entry.path().extension() != ".cpp") { continue; }
        const auto lines = readFileLines(entry.path());
        if (!lines) { continue; }
        for (const auto &line : *lines) {
            for (auto it = std::sregex_iterator(line.begin(), line.end(), kTest); it != std::sregex_iterator(); ++it) {
                names.push_back((*it)[1].str() + "." + (*it)[2].str());
            }
        }
    }
    return names;
}

// The patterns of every --ctest-exclude "<regex>" in a workflow, with YAML's doubled backslashes undone.
std::vector<std::string> parse_ctest_excludes(const fs::path &workflow_path)
{
    std::vector<std::string> patterns;
    const auto lines = readFileLines(workflow_path);
    if (!lines) { return patterns; }
    static const std::regex kExclude(R"re(--ctest-exclude\s+"([^"]+)")re");
    for (const auto &line : *lines) {
        std::smatch match;
        if (!std::regex_search(line, match, kExclude)) { continue; }
        std::string pattern = match[1].str();
        for (std::size_t pos = 0; (pos = pattern.find(R"(\\)", pos)) != std::string::npos; ++pos) {
            pattern.erase(pos, 1);
        }
        patterns.push_back(pattern);
    }
    return patterns;
}

}// namespace

// The Windows lanes start the fuzz suite by file name, so a renamed suite target would leave them running nothing.
TEST(BuildIntegrity, TheWindowsRunnersStartTheFuzzSuiteCMakeBuilds)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const std::string suite = parse_fuzz_suite_target(repo_root / "Test" / "fuzz" / "CMakeLists.txt");
    ASSERT_FALSE(suite.empty()) << "found no kataglyphis_add_fuzz_suite(<name> ...) in Test/fuzz/CMakeLists.txt";

    std::vector<std::string> missing;
    for (const char *script : { "Invoke-WindowsLane.ps1", "Invoke-ClangClDebug.ps1", "Build-Windows.config.psd1" }) {
        const fs::path path = repo_root / "scripts" / "windows" / script;
        const auto lines = readFileLines(path);
        ASSERT_TRUE(lines.has_value()) << "could not open " << path.string();
        bool found = false;
        for (const auto &line : *lines) { found = found || line.find("'" + suite + ".exe'") != std::string::npos; }
        if (!found) { missing.push_back(path.string()); }
    }
    EXPECT_TRUE(missing.empty()) << "these runners never start '" << suite
                                 << ".exe', the suite Test/fuzz builds:" << joinViolations(missing);
}

// On Linux the fuzz seeds run only through ctest, so an exclude that matched one would drop it without a trace.
TEST(BuildIntegrity, NoLinuxCtestExcludeDropsAFuzzTest)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const std::vector<std::string> tests = parse_fuzz_suite_test_names(repo_root / "Test" / "fuzz");
    ASSERT_FALSE(tests.empty()) << "parsed no TEST or FUZZ_TEST out of Test/fuzz/*.cpp";
    const fs::path workflow = repo_root / ".github" / "workflows" / "reusable-linux.yml";
    const std::vector<std::string> excludes = parse_ctest_excludes(workflow);
    ASSERT_FALSE(excludes.empty()) << "parsed no --ctest-exclude \"<regex>\" out of " << workflow.string();

    std::vector<std::string> dropped;
    for (const auto &pattern : excludes) {
        const std::regex exclude(pattern);
        for (const auto &test : tests) {
            if (std::regex_search(test, exclude)) { dropped.push_back(test + " by " + pattern); }
        }
    }
    EXPECT_TRUE(dropped.empty()) << workflow.string() << " excludes fuzz tests from ctest:" << joinViolations(dropped);
}

// BuildIntegrity reads sources, so one compiler is enough and none is too few; StructLayout asks the compiler, so all run it.
TEST(BuildIntegrity, OneLinuxCtestRunKeepsTheSourceChecksAndEveryOneTheStructLayout)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path workflow = repo_root / ".github" / "workflows" / "reusable-linux.yml";
    const auto lines = readFileLines(workflow);
    ASSERT_TRUE(lines.has_value()) << "could not open " << workflow.string();
    const auto runs = std::count_if(lines->begin(), lines->end(), [](const std::string &line) {
        return line.find("/run-ctest.sh") != std::string::npos;
    });

    const std::string source_check = "BuildIntegrity.OneLinuxCtestRunKeepsTheSourceChecksAndEveryOneTheStructLayout";
    const std::string layout_check = "StructLayout.SharedStructOffsetsMatchTheCompiledSpirv";
    std::ptrdiff_t without_source_checks = 0;
    for (const auto &pattern : parse_ctest_excludes(workflow)) {
        const std::regex exclude(pattern);
        if (std::regex_search(source_check, exclude)) { ++without_source_checks; }
        EXPECT_FALSE(std::regex_search(layout_check, exclude)) << pattern << " excludes " << layout_check;
    }
    EXPECT_EQ(runs - without_source_checks, 1)
      << workflow.string() << ": " << without_source_checks << " of " << runs
      << " ctest runs exclude BuildIntegrity, and exactly one, clang-tests, must keep it";
}

// A share that no job runs would drop its tests in silence: the matrix must count 1 to N, and ctest must split by N.
TEST(BuildIntegrity, TheClangTestJobsRunEveryShareOfTheTests)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path workflow = repo_root / ".github" / "workflows" / "reusable-linux.yml";
    const auto lines = readFileLines(workflow);
    ASSERT_TRUE(lines.has_value()) << "could not open " << workflow.string();

    std::string shares;
    std::string expected;
    const std::regex matrix(R"(^\s+share: \[(.+)\]\s*$)");
    std::ptrdiff_t shared_runs = 0;
    for (const auto &line : *lines) {
        std::smatch match;
        if (std::regex_match(line, match, matrix)) { shares += match[1].str(); }
        if (line.find(R"(--share "${{ matrix.share }}/${{ strategy.job-total }}")") != std::string::npos) {
            ++shared_runs;
        }
    }
    const auto count = shares.empty() ? 0 : std::count(shares.begin(), shares.end(), ',') + 1;
    for (std::ptrdiff_t share = 1; share <= count; ++share) {
        expected += (share == 1 ? "" : ", ") + std::to_string(share);
    }
    EXPECT_GE(count, 1) << workflow.string() << " names no share";
    EXPECT_EQ(shares, expected) << workflow.string() << ": the shares must count up from 1";
    EXPECT_EQ(shared_runs, 1) << workflow.string() << ": one ctest run must take its share of the tests";
}

// A step that asks for a part its job's matrix does not name is skipped, and the job stays green.
TEST(BuildIntegrity, EveryPartALinuxStepAsksForIsInItsJobsMatrix)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path workflow = repo_root / ".github" / "workflows" / "reusable-linux.yml";
    const auto lines = readFileLines(workflow);
    ASSERT_TRUE(lines.has_value()) << "could not open " << workflow.string();

    const std::regex job_line(R"(^  ([a-z0-9-]+):\s*$)");
    const std::regex parts_line(R"(^\s+part: (.+)$)");
    const std::regex asked_part(R"(matrix\.part [!=]= '([a-z]+)')");
    std::string job;
    std::map<std::string, std::string> parts;
    std::vector<std::pair<std::string, std::string>> asked;
    for (const auto &line : *lines) {
        std::smatch match;
        if (std::regex_match(line, match, job_line)) { job = match[1].str(); }
        if (std::regex_match(line, match, parts_line)) { parts[job] = match[1].str(); }
        for (std::sregex_iterator part(line.begin(), line.end(), asked_part), end; part != end; ++part) {
            asked.emplace_back(job, (*part)[1].str());
        }
    }
    ASSERT_FALSE(asked.empty()) << "parsed no matrix.part == '<name>' out of " << workflow.string();

    std::vector<std::string> unknown;
    for (const auto &[asking_job, part] : asked) {
        if (!std::regex_search(parts[asking_job], std::regex("\\b" + part + "\\b"))) {
            unknown.push_back(asking_job + " asks for " + part);
        }
    }
    EXPECT_TRUE(unknown.empty()) << workflow.string() << " has steps that never run:" << joinViolations(unknown);
}

// It ran after the tests once, so a wrong line break took over an hour to show.
TEST(BuildIntegrity, TheFormatCheckRunsBeforeTheFirstBuild)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path workflow = repo_root / ".github" / "workflows" / "reusable-linux.yml";
    const auto lines = readFileLines(workflow);
    ASSERT_TRUE(lines.has_value()) << "could not open " << workflow.string();
    const auto first = [&lines](const std::string &needle) {
        return std::find_if(lines->begin(), lines->end(), [&needle](const std::string &line) {
            return line.find(needle) != std::string::npos;
        });
    };

    const auto format_check = first("--only-format-check");
    ASSERT_NE(format_check, lines->end()) << workflow.string() << " checks no format";
    EXPECT_LT(format_check, first("/cmake-configure-build.sh")) << workflow.string();
}
