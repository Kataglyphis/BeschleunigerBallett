#!/usr/bin/env bash
# test-docs-build-web.sh: docs-build-web.sh hands the demo's folder to OxidANT's site script, and the docs appear with the demo or, with a warning, without it.
set -u

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${here}/../lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/lib/test-harness.sh
source "${_harness}"
logging="$(antfrastructure_path linux/scripts/01-core/logging.sh)" || exit 1
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

# The real script beside a common.sh with the hub's logging and stubbed hub calls; the docs build says what Sphinx would copy, or fails without the folder.
repo="${work}/repo"
site="docs/source/_webgpu_demo"
oxidant="${repo}/third_party/OxidANT/scripts/linux"
mkdir -p "${repo}/scripts/linux/lib" "${oxidant}"
cp "${here}/../docs-build-web.sh" "${repo}/scripts/linux/"
printf 'source %q\nantfrastructure_source() { :; }\nrequire_container_run() { :; }\ndocs_build_main() { cd %q && echo "docs built with: $(find . -type f | paste -sd, -)"; }\n' \
  "${logging}" "${site}" > "${repo}/scripts/linux/lib/common.sh"
# OxidANT's script as it behaves: 2 before it writes anything, for a folder with files too; 1 with a part of the site in place.
cat > "${oxidant}/webgpu-demo-site.sh" <<'EOF'
#!/usr/bin/env bash
echo "site for $1, root ${KATAGLYPHIS_REPO_ROOT:-its own}, hub ${ANTFRASTRUCTURE_DIR:-its own}"
[ "${FAKE_SITE_RC:-0}" != 2 ] && [ -z "$(ls -A "$1" 2>/dev/null)" ] || exit 2
mkdir -p "$1" && touch "$1/index.html"
exit "${FAKE_SITE_RC:-0}"
EOF

# run_script [NAME=VALUE]...: the script in the copied repository; its output goes to ${work}/out.
run_script() { (cd "${repo}" && env -u GITHUB_ACTIONS "$@" bash scripts/linux/docs-build-web.sh > "${work}/out" 2>&1); }

t_case "the docs appear without the demo when OxidANT's script cannot start"
t_assert_rc 0 run_script FAKE_SITE_RC=2
t_assert_grep "${work}/out" "The WebGPU demo's site could not be built; the docs build without it"
t_assert_grep "${work}/out" '^docs built with: $'

t_case "OxidANT's script gets the folder Sphinx copies by its whole path, and neither this repository's root nor its hub"
t_assert_rc 0 run_script
t_assert_grep "${work}/out" "^site for .*/repo/${site}/webgpu-demo, root its own, hub its own\$"
t_assert_grep "${work}/out" '^docs built with: \./webgpu-demo/index\.html$'
t_assert_no_grep "${work}/out" 'could not be built'

t_case "the last build's site goes before the next one"
touch "${repo}/${site}/webgpu-demo/old.glb"
t_assert_rc 0 run_script
t_assert_grep "${work}/out" '^docs built with: \./webgpu-demo/index\.html$'

t_case "a site that could not be built leaves nothing of it, and the docs appear without it, with a warning"
t_assert_rc 0 run_script FAKE_SITE_RC=1
t_assert_grep "${work}/out" "The WebGPU demo's site could not be built; the docs build without it"
t_assert_grep "${work}/out" '^docs built with: $'
t_assert_rc 0 run_script FAKE_SITE_RC=1 GITHUB_ACTIONS=true
t_assert_grep "${work}/out" "^::warning::The WebGPU demo's site could not be built; the docs publish without it\$"

t_case "the pinned OxidANT has the script, which a moved one would turn into docs without a demo"
t_assert_ok test -f "${here}/../../../third_party/OxidANT/scripts/linux/webgpu-demo-site.sh"

t_summary
