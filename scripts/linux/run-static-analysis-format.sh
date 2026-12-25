#!/usr/bin/env bash
# run-static-analysis-format.sh - this repo's roots for the hub's C++ gates (lib/code-quality.sh, whose header lists the Windows divergences).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# shellcheck source=lib/common.sh
source "${SCRIPT_DIR}/lib/common.sh"
require_container_run

# Not a third_party literal: antfrastructure_source honours ANTFRASTRUCTURE_DIR.
antfrastructure_source linux/scripts/lib/code-quality.sh

BUILD_DIR="build"
PRESET="linux-debug-clang"
SCAN_BUILD_OUT="scan-build-reports"
STEPS=(run_format_and_tidy run_scan_build)

# Read by lib/code-quality.sh.
CODE_QUALITY_PROJECT_ROOT="${ROOT_DIR}"
CODE_QUALITY_CMAKE_EXCLUDE_PATHS=('./build*/*' './.venv/*' './third_party/*')
CODE_QUALITY_CLANG_TIDY_FIX=false
# clang-tidy crashed in modernize-use-scoped-lock.
CODE_QUALITY_CLANG_TIDY_ARGS=(-checks=-modernize-use-scoped-lock)

# Windows tidies Src only; see divergence 1 in code-quality.sh.
CPP_SOURCE_ROOTS=(Src Test)
# Plus the one C file outside them, so this gate grades the same files as the Windows check.
FORMAT_SOURCE_ROOTS=(Src Test scripts/riscv64)
# Without Src/KomputePlayground: the analysis build leaves it off, so its units have no compile-DB entry.
IWYU_SOURCE_ROOTS=(Src/GraphicsEngineVulkan Src/shared Test)
# IWYU's older clang cannot load the build's vulkan.hpp module; without modules it reads the header as text.
CODE_QUALITY_IWYU_ARGS+=(-Xclang -fno-cxx-modules)

run_format_check() {
  code_quality_gate_clang_format "${FORMAT_SOURCE_ROOTS[@]}"
  code_quality_gate_cmake_format
}

# Rewrites in place, unlike the check, so CI never runs it.
run_format_and_tidy() {
  local files=()
  code_quality_ensure_cmake_format
  require_tools cmake-format clang-format clang-tidy
  mapfile -t files < <(code_quality_find_cmake_files)
  code_quality_run_cmake_format "${files[@]}"
  code_quality_require_pinned_clang_format
  mapfile -t files < <(code_quality_find_cpp_files "${CPP_SOURCE_ROOTS[@]}")
  code_quality_run_clang_format "${files[@]}"
  code_quality_gate_clang_tidy "${BUILD_DIR}" logs/code-quality/clang-tidy.txt "${CPP_SOURCE_ROOTS[@]}"
}

run_iwyu() {
  require_tools iwyu_tool
  code_quality_gate_iwyu "${BUILD_DIR}" logs/code-quality/iwyu.txt "${IWYU_SOURCE_ROOTS[@]}"
}

# The whole program, in a build tree of its own.
run_scan_build() {
  require_tools cmake clang++ scan-build
  code_quality_gate_scan_build "${PRESET}" BeschleunigerBallett "${BUILD_DIR}-scan-build" "${SCAN_BUILD_OUT}"
}

usage() {
  cat <<'EOF'
Usage: run-static-analysis-format.sh [options]

Formatting and static analysis over ANTfrastructure's gates. By default it formats in place, runs clang-tidy and then
scan-build.

Options:
  --build-dir <path>        Build directory whose compile_commands.json clang-tidy and IWYU read (default: build)
  --preset <name>           Configure preset scan-build analyses (default: linux-debug-clang)
  --scan-build-out <path>   Output directory for scan-build reports (default: scan-build-reports)
  --fix                     Apply clang-tidy fixes (-fix)

  --only-format             Only format in place and run clang-tidy
  --only-format-check       Only check clang-format (pinned LLVM) and cmake-format; fail on any drift (CI)
  --only-scan-build         Only scan-build, in a fresh <build-dir>-scan-build tree; red on a finding or on nothing analysed
  --only-iwyu               Only the IWYU report over the units without modules

  -h, --help                Show this help
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) BUILD_DIR="${2:?--build-dir needs a path}"; shift 2 ;;
    --preset) PRESET="${2:?--preset needs a name}"; shift 2 ;;
    --scan-build-out) SCAN_BUILD_OUT="${2:?--scan-build-out needs a path}"; shift 2 ;;
    --fix) CODE_QUALITY_CLANG_TIDY_FIX=true; shift ;;
    --only-format) STEPS=(run_format_and_tidy); shift ;;
    --only-format-check) STEPS=(run_format_check); shift ;;
    --only-scan-build) STEPS=(run_scan_build); shift ;;
    --only-iwyu) STEPS=(run_iwyu); shift ;;
    -h | --help) usage; exit 0 ;;
    *) err "Unknown argument: $1" ;;
  esac
done

# shellcheck disable=SC2034 # code-quality.sh appends it to a missing compile DB's error
CODE_QUALITY_COMPILE_DB_HINT="e.g. scripts/linux/cmake-configure-build.sh --build-dir ${BUILD_DIR} --preset ${PRESET}"

cd "${ROOT_DIR}"
for step in "${STEPS[@]}"; do
  info "== ${step} =="
  "${step}"
done
info "Static analysis and formatting completed successfully."
