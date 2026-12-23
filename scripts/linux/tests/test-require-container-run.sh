#!/usr/bin/env bash
# test-require-container-run.sh: every build, test and lint entry point refuses a host run; the hub tests the guard itself.
set -u

scripts="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${scripts}/lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/lib/test-harness.sh
source "${_harness}"

t_case "every build, test and lint entry point refuses a host run"
# Not here: run-{debug,profile,release}.sh open a window on the host, check-deb-layout.sh runs on CI's bare runner.
for entry in build-coverage-gcovr build-coverage-llvm cmake-configure-build compare-renderer-pixels compile-slang-shaders \
  docs-build-web run-cargo-lints run-cargo-tests run-ctest run-lint-gates run-perf-suite run-riscv64-tests \
  run-static-analysis-format wasm-size-budget; do
  t_assert_container_only "${scripts}/${entry}.sh"
done

t_summary
