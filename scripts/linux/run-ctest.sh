#!/usr/bin/env bash
# run-ctest.sh [--virtual-display] - this project's defaults over ANTfrastructure's lib/ctest-run.sh.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=lib/common.sh
source "${SCRIPT_DIR}/lib/common.sh"
require_container_run

# Not a third_party literal: antfrastructure_source honours ANTFRASTRUCTURE_DIR.
antfrastructure_source linux/scripts/lib/ctest-run.sh

CTEST_RUN_DEFAULT_BUILD_DIR="build"
CTEST_RUN_DEFAULT_BUILD_TYPE="Debug"
# As many tests at a time as cores and free memory allow; a caller's own -j after -- wins.
export CTEST_RUN_DEFAULT_JOBS=auto CTEST_RUN_TEST_MB=3000
CTEST_RUN_USAGE_INTRO="Runs the BeschleunigerBallett test suite inside the Linux container image."

# No default --ctest-exclude: the suites differ per lane, so reusable-linux.yml passes it.

# Xvfb lets the GPU suites render on llvmpipe; xvfb-run hangs as PID 1, hence a child, not exec.
if [[ "${1:-}" == "--virtual-display" ]]; then
  shift
  # Sync validation rides along with the GPU suites: 921 s against 900 s on llvmpipe (docs/source/gpu-golden-testing.md).
  export VK_KHRONOS_VALIDATION_VALIDATE_SYNC=1
  # Both default off and hide a class each: a load op after another pass's store, a shader's descriptor accesses.
  export VK_KHRONOS_VALIDATION_SYNCVAL_LOAD_OP_AFTER_STORE_OP_VALIDATION=1
  export VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC=1
  # Each test renders on this many cores.
  export LP_NUM_THREADS="${LP_NUM_THREADS:-2}"
  # A path tracing test fills four cores alone: four at a time took 8726 s with five past ctest's 1500 s limit, two took 5909 s.
  if [[ "${TEST_TIER:-}" == full ]]; then
    export CTEST_RUN_TEST_THREADS=2
  fi
  # The GPU suites run for real here, so GpuTestGuard.hpp fails a GPU test that would skip (OxidANT's variable).
  export KATAGLYPHIS_REQUIRE_GPU=1
  # Only lavapipe, unless a GPU run names its ICD: on runner image 20261116 another ICD found a DRM node and leaked.
  if [[ -z "${VK_ICD_FILENAMES:-}${VK_DRIVER_FILES:-}${VK_LOADER_DRIVERS_SELECT:-}" ]]; then
    export VK_LOADER_DRIVERS_SELECT='*lvp*'
  fi
  # ctest's own Skipped too: every GPU test runs on llvmpipe (none of 96 skipped, 2026-11-19), so a skip is a bug.
  skipped_fails=(--fail-on-skipped '^(GoldenRender|Integration)\.')
  # Most tests ignore validation messages, so a hazard or a VUID reaches the verdict only through ctest's log (CON291).
  log_fails=(--fail-on-log-pattern 'SYNC-HAZARD|VUID-')
  # Each GPU test is its own process; a folder per run shares one IBL bake between them and never keeps one (AmbientMaps.cpp).
  if [[ -z "${KATAGLYPHIS_IBL_CACHE_DIR:-}" ]]; then
    KATAGLYPHIS_IBL_CACHE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/kataglyphis-ibl-cache.XXXXXX")"
    export KATAGLYPHIS_IBL_CACHE_DIR
    trap 'rm -rf "${KATAGLYPHIS_IBL_CACHE_DIR}"' EXIT
  fi
  # -noreset: a golden's GLFW probe disconnects, and a window opened while Xvfb resets found no display.
  xvfb-run -a -s "-screen 0 1920x1080x24 -noreset" bash "${BASH_SOURCE[0]}" "${skipped_fails[@]}" "${log_fails[@]}" "$@"
  exit 0
fi

# In an || list, as the hub runs it: its functions do not expect errexit.
ctest_rc=0
ctest_run_main "$@" || ctest_rc=$?
exit "${ctest_rc}"
