#!/usr/bin/env bash
# docs-build-web.sh - this project's paths and OxidANT's WebGPU demo over ANTfrastructure's lib/docs-build.sh.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=lib/common.sh
source "${SCRIPT_DIR}/lib/common.sh"
require_container_run
# Not a third_party literal: antfrastructure_source honours ANTFRASTRUCTURE_DIR.
antfrastructure_source linux/scripts/lib/docs-build.sh

# Directory the C++ build wrote its Doxygen/Graphviz SVGs to.
DOCS_OUT="${1:-${DOCS_OUT:-build/build/html}}"

# Repo-root relative: the library resolves them against DOCS_BUILD_PROJECT_ROOT (cwd by default).
DOCS_BUILD_SVG_SOURCE_DIR="${DOCS_OUT}"
DOCS_BUILD_UV_VENV_CREATE_SCRIPT="${SCRIPT_DIR}/lib/uv-venv-create.sh"
DOCS_BUILD_UV_INSTALL_REQUIREMENTS_SCRIPT="${SCRIPT_DIR}/lib/uv-sync-project.sh"

# html_extra_path must exist under -W, demo or not.
mkdir -p docs/source/_webgpu_demo
demo="${PWD}/docs/source/_webgpu_demo/webgpu-demo"
# The last build's site: OxidANT's script writes into an empty folder only.
rm -rf "${demo}"
info "Building the WebGPU demo's site from the pinned renderer"
# OxidANT's script finds its own root and hub only without this repository's.
if env -u KATAGLYPHIS_REPO_ROOT -u ANTFRASTRUCTURE_DIR \
    bash third_party/OxidANT/scripts/linux/webgpu-demo-site.sh "${demo}"; then
    info "The WebGPU demo's site is in ${demo}"
else
    # A demo without its notices or its worker must not publish.
    rm -rf "${demo}"
    if [ -n "${GITHUB_ACTIONS:-}" ]; then
        echo "::warning::The WebGPU demo's site could not be built; the docs publish without it"
    else
        warn "The WebGPU demo's site could not be built; the docs build without it"
    fi
fi

docs_build_main
