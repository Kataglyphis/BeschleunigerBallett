#!/usr/bin/env bash
# This repo's script suites, run by the hub's pre-push hook after the lint gates and by the lint workflow.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/../.."
exec bash third_party/ANTfrastructure/linux/scripts/tests/run-tests.sh --root "$PWD" "$@"
