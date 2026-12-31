#!/usr/bin/env bash
# run-static-analysis-format.sh over stand-in tools in a small copy of the tree: this repo's roots, preset and target; the hub tests the gates themselves.
set -u

scripts="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${scripts}/lib/antfrastructure.sh"
_fixture="$(antfrastructure_path linux/scripts/tests/analysis-tools-fixture.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/tests/analysis-tools-fixture.sh
source "${_fixture}"

# The script finds its project from its own folder, so the tree holds a copy of it.
analysis_tree .gersemirc CMakeLists.txt Src/GraphicsEngineVulkan/engine.cpp Src/GraphicsEngineVulkan/engine.hpp Src/shared/log.cpp \
  Src/KomputePlayground/play.cpp Test/engine_test.cpp scripts/riscv64/probe.c third_party/dep/CMakeLists.txt build-scan-build/CMakeCache.txt
mkdir -p "${ANALYSIS_TREE}/scripts/linux/lib"
cp "${scripts}/run-static-analysis-format.sh" "${ANALYSIS_TREE}/scripts/linux/"
cp "${scripts}"/lib/*.sh "${ANALYSIS_TREE}/scripts/linux/lib/"
analyse() { analysis_run bash scripts/linux/run-static-analysis-format.sh "$@"; }
calls() { cat "${ANALYSIS_FIXTURE}/calls"; }
sources="Src/GraphicsEngineVulkan/engine.cpp Src/GraphicsEngineVulkan/engine.hpp Src/KomputePlayground/play.cpp Src/shared/log.cpp Test/engine_test.cpp"

t_case "the format check reads every hand-written C and C++ file and rewrites none"
t_assert_ok analyse --only-format-check
t_assert_eq "${sources} scripts/riscv64/probe.c" "$(analysis_files clang-format)"
t_assert_contains "$(calls | grep '^gersemi --cache-dir')" " --check --warnings-as-errors --config .gersemirc -- ./CMakeLists.txt"
t_assert_no_grep "${ANALYSIS_FIXTURE}/calls" "clang-format .*-i |clang-tidy|scan-build"
: > "${ANALYSIS_TREE}/scripts/riscv64/drifted.c"
t_assert_fails analyse --only-format-check
rm "${ANALYSIS_TREE}/scripts/riscv64/drifted.c"

t_case "the format run formats in place, then clang-tidy reads Src and Test without the check that crashes"
t_assert_ok analyse --only-format
t_assert_eq "${sources}" "$(analysis_files clang-format)"
t_assert_contains "$(calls)" "clang-format -i "
t_assert_eq "${sources/ Src\/GraphicsEngineVulkan\/engine.hpp/}" "$(analysis_files clang-tidy)"
t_assert_contains "$(calls)" "clang-tidy -p "
t_assert_contains "$(calls)" "-checks=-modernize-use-scoped-lock"
t_assert_no_grep "${ANALYSIS_FIXTURE}/calls" " -fix"
t_assert_contains "$(cat "${ANALYSIS_TREE}/logs/code-quality/clang-tidy.txt")" "bugprone-integer-division"

t_case "IWYU leaves out KomputePlayground, which the analysis build does not compile"
t_assert_ok analyse --only-iwyu
t_assert_eq "Src/GraphicsEngineVulkan/engine.cpp Src/shared/log.cpp Test/engine_test.cpp" "$(analysis_files iwyu_tool)"
t_assert_contains "$(cat "${ANALYSIS_TREE}/logs/code-quality/iwyu.txt")" "has correct #includes"

t_case "IWYU reads vulkan.hpp as text, not the build's module file"
t_assert_contains "$(calls | sed -n 's/^iwyu_tool .* -- //p')" "-Xclang -fno-cxx-modules"

t_case "scan-build analyses the program in a tree of its own from the Clang debug preset, and a finding fails"
t_assert_ok analyse --only-scan-build
t_assert_contains "$(calls)" "cmake --preset linux-debug-clang -B build-scan-build "
t_assert_contains "$(calls)" "cmake --build build-scan-build --target BeschleunigerBallett"
STUB_SCAN_BUG=1 t_assert_fails analyse --only-scan-build

t_case "without a choice it formats, then runs scan-build; an unknown option is refused"
t_assert_ok analyse
t_assert_contains "$(calls)" "clang-tidy -p "
t_assert_contains "$(calls)" "--target BeschleunigerBallett"
t_assert_fails analyse --only-nothing
t_assert_eq "" "$(calls)"

t_summary
