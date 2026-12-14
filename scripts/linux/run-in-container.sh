#!/usr/bin/env bash
# run-in-container.sh <command...>; the hub runner adds the S3 level, RUSTC_WRAPPER and KATAGLYPHIS_IN_CONTAINER.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=lib/antfrastructure.sh
source "${SCRIPT_DIR}/lib/antfrastructure.sh"

[[ $# -gt 0 ]] || { echo "usage: run-in-container.sh <command...>" >&2; exit 2; }
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# bb-sccache, not the runner's checkout-named default, so every clone of this repo shares one disk level.
antfrastructure_exec linux/scripts/run-in-ci-image.sh "${REPO_ROOT}" \
  --user 0:0 \
  --env HOME=/tmp/home \
  --env CARGO_HOME=/cargo \
  --volume bb-build:/build \
  --volume bb-cargo:/cargo \
  --volume bb-sccache:/var/cache/sccache \
  -- "$@"
