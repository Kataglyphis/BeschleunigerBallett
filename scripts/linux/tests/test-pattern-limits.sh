#!/usr/bin/env bash
# quality-report.toml's pattern rows on a planted tree; run-lint-gates.sh grades the real one.
set -u

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${here}/../lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/lib/test-harness.sh
source "${_harness}"
gate="$(antfrastructure_path linux/scripts/verify_pattern_limits.py)" || exit 1
work="$(mktemp -d)" || exit 1
trap 'rm -rf "${work}"' EXIT
cp "${here}/../../../quality-report.toml" "${work}/" || exit 1
mkdir -p "${work}/Src/engine" "${work}/cmake" || exit 1
git -C "${work}" init -q || exit 1

# Usage: grade LINE [FILE]; the rows' verdict on a tree whose FILE, else a source under a nested Src/ directory, holds LINE.
grade() {
  local file="${work}/${2:-Src/engine/load.cpp}" rc=0
  printf '# planted\n  %s\n' "$1" > "${file}"
  git -C "${work}" add -A
  python3 "${gate}" --root "${work}" > "${work}/out" 2>&1 || rc=$?
  : > "${file}"
  return "${rc}"
}

t_case 'a throwing overload under a nested Src/ directory fails the lint gates'
for call in 'std::filesystem::create_directories(dir);' 'std::filesystem::recursive_directory_iterator it(root);' \
  'auto cwd = std::filesystem::current_path();' 'auto when = std::filesystem::last_write_time(path);'; do
  t_assert_rc 1 grade "${call}"
done

t_case 'the error_code overloads and a default-constructed end iterator pass'
for call in 'std::filesystem::create_directories(dir, ec);' 'std::filesystem::directory_iterator it(root, ec);' \
  'auto cwd = std::filesystem::current_path(ec);' 'const std::filesystem::directory_iterator end;'; do
  t_assert_rc 0 grade "${call}"
done

t_case 'a path as text in the ANSI code page fails the lint gates'
for call in 'spdlog::info("Saved {}", path.string());' 'out << it->path().string();' 'open(path->string());' \
  'auto text = path.generic_string();'; do
  t_assert_rc 1 grade "${call}"
done

t_case 'a UTF-8 or wide name and a plain string pass'
for call in 'auto text = Shared::utf8PathText(path);' 'auto text = path.u8string();' 'open(path.wstring());' \
  'open(path.native());' 'return std::string();'; do
  t_assert_rc 0 grade "${call}"
done

t_case 'a sanitizer flag set by hand in the build fails the lint gates'
for file in CMakeLists.txt Src/engine/CMakeLists.txt cmake/Extra.cmake CMakePresets.json; do
  t_assert_rc 1 grade 'target_compile_options(engine PUBLIC -fsanitize=address)' "${file}"
done

t_case "a sanitizer option and a source's mention of the flag pass"
t_assert_rc 0 grade '"myproject_ENABLE_SANITIZER_ADDRESS": "ON"' CMakePresets.json
t_assert_rc 0 grade '// Built with -fsanitize=address.'

t_summary
