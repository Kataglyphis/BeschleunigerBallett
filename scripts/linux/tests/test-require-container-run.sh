#!/usr/bin/env bash
# test-require-container-run.sh: a build entry point refuses a host run; only the launcher's marker 1 passes the guard.
set -u

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${here}/../lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/lib/test-harness.sh
source "${_harness}"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

# The probe sources the real common.sh, passes the guard and says so.
probe="${work}/probe.sh"
printf '#!/usr/bin/env bash\nset -euo pipefail\nsource %q\nrequire_container_run\necho "guard passed"\n' \
  "${here}/../lib/common.sh" > "${probe}"

# run_probe [VAR=VALUE...]: the probe's exit code; its output goes to ${work}/out.
run_probe() { (cd "${work}" && env -u KATAGLYPHIS_IN_CONTAINER "$@" bash "${probe}" > "${work}/out" 2>&1); }

t_case "a host run without the marker stops with exit 2 and names the launcher"
t_assert_rc 2 run_probe
t_assert_grep "${work}/out" 'scripts/linux/run-in-container\.sh bash scripts/linux/probe\.sh'
t_assert_no_grep "${work}/out" 'guard passed'

t_case "a marker other than 1 does not pass the guard"
t_assert_rc 2 run_probe KATAGLYPHIS_IN_CONTAINER=0

t_case "the marker 1, which run-in-container.sh sets, passes the guard"
t_assert_rc 0 run_probe KATAGLYPHIS_IN_CONTAINER=1
t_assert_grep "${work}/out" '^guard passed$'

# Not here: run-{debug,profile,release}.sh open a window on the host, check-deb-layout.sh runs on CI's bare runner.
for entry in build-coverage-gcovr build-coverage-llvm cmake-configure-build compare-renderer-pixels compile-slang-shaders \
  docs-build-web run-cargo-lints run-cargo-tests run-ctest run-lint-gates run-perf-suite run-riscv64-tests \
  run-static-analysis-format wasm-size-budget; do
  t_case "${entry}.sh calls the guard"
  t_assert_grep "${here}/../${entry}.sh" '^require_container_run$'
done

t_summary
