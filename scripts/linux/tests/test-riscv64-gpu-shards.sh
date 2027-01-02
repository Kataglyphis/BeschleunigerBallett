#!/usr/bin/env bash
# test-riscv64-gpu-shards.sh: the shard list of the riscv64 GPU run, and the Saturday sample that walks through it.
set -u

scripts="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${scripts}/lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/lib/test-harness.sh
source "${_harness}"

shards() { bash "${scripts}/run-riscv64-tests.sh" --list-gpu-shards "$@"; }
# One name a line, from the JSON list.
names() { tr -d '[]"' | tr ',' '\n'; }

t_case "the full list names every shard once"
all="$(shards | names)"
t_assert_eq "" "$(sort <<< "${all}" | uniq -d)"

t_case "a sample is one raster shard and one other"
t_assert_eq '["raster-1","clouds"]' "$(shards sample 0)"
t_assert_eq 2 "$(shards sample | names | wc -l)"

t_case "the samples of successive weeks reach every shard"
count="$(wc -l <<< "${all}")"
sampled="$(for ((week = 2900; week < 2900 + count; week++)); do shards sample "${week}" | names; done | sort -u)"
t_assert_eq "$(sort <<< "${all}")" "${sampled}"

t_case "a chosen list is kept, and an unknown name fails"
t_assert_eq '["raster-3","clouds"]' "$(shards 'raster-3, clouds')"
t_assert_rc 2 shards raster-999

t_summary
