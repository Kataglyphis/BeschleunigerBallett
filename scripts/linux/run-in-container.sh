#!/usr/bin/env bash
# run-in-container.sh <command...>; no S3 sccache level: the hub runner has no /run/secrets/sccache_s3 mount.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=lib/antfrastructure.sh
source "${SCRIPT_DIR}/lib/antfrastructure.sh"

[[ $# -gt 0 ]] || { echo "usage: run-in-container.sh <command...>" >&2; exit 2; }
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

antfrastructure_exec linux/scripts/run-in-ci-image.sh "${REPO_ROOT}" \
  --user 0:0 \
  --env HOME=/tmp/home \
  --env CARGO_HOME=/cargo \
  --env KATAGLYPHIS_IN_CONTAINER=1 \
  --volume bb-build:/build \
  --volume bb-cargo:/cargo \
  --volume bb-sccache:/var/cache/sccache \
  -- "$@"
