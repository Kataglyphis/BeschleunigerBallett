#!/usr/bin/env bash
# Wraps the .deb CPack built as a Flatpak, so it ships the same launcher, libraries and resources.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "${script_dir}/../.." && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${script_dir}/lib/antfrastructure.sh"
antfrastructure_source linux/scripts/lib/app-packaging.sh

build_dir="${1:?usage: package-flatpak.sh <build-dir> [--smoke]}"
build_dir="$(realpath "${build_dir}")"
app_id=de.jonasheinle.BeschleunigerBallett
debs=("${build_dir}"/*.deb)
[[ -f "${debs[0]}" && ${#debs[@]} -eq 1 ]] || { echo "Error: expected exactly one .deb in ${build_dir}" >&2; exit 1; }
case "$(uname -m)" in
  x86_64) matrix_arch=x64 ;;
  aarch64) matrix_arch=arm64 ;;
  *) echo "Error: no Flatpak for $(uname -m)" >&2; exit 1 ;;
esac

work="${KATAGLYPHIS_PACKAGING_WORKDIR:-/tmp/packaging-work}/flatpak-bundle"
rm -rf "${work}"
mkdir -p "${work}"
dpkg-deb -x "${debs[0]}" "${work}"
bundle="${work}/usr"
# The hub's packager runs a file at the bundle's root; the .deb's launcher sits in bin/.
printf '#!/bin/sh\nexec "$(dirname "$(readlink -f "$0")")/bin/BeschleunigerBallett" "$@"\n' > "${bundle}/beschleunigerballett"
chmod 0755 "${bundle}/beschleunigerballett"

export APP_PACKAGING_BUNDLE_DIR="${bundle}"
export APP_PACKAGING_BINARY_NAME=beschleunigerballett
APP_PACKAGING_VERSION="$(dpkg-deb -f "${debs[0]}" Version)"
export APP_PACKAGING_VERSION
export APP_PACKAGING_APP_ID="${app_id}"
export APP_PACKAGING_DESKTOP_FILE="${repo_root}/docs/packaging/BeschleunigerBallett.desktop"
export APP_PACKAGING_ICON_FILE="${repo_root}/images/Engine_logo.png"
export APP_PACKAGING_OUT_DIR="${build_dir}"

app_packaging_ensure_flatpak_runtime
app_packaging_package_linux_bundle_flatpak "${matrix_arch}" BeschleunigerBallett
flatpak_file="${build_dir}/beschleunigerballett-${APP_PACKAGING_VERSION}.flatpak"
python3 "$(antfrastructure_path linux/scripts/verify_package_license.py)" "${flatpak_file}" \
  --require "files/lib/beschleunigerballett/share/licenses/BeschleunigerBallett/LICENSE=${repo_root}/LICENSE"

[[ "${2:-}" == --smoke ]] || exit 0
# A user install asks malcontent on the system bus, which a container lacks; on an empty bus it skips the check.
{ read -r bus && read -r bus_pid; } < <(dbus-daemon --session --address="unix:path=$(mktemp -u)" --fork --print-address=1 --print-pid=1)
[[ -n "${bus_pid:-}" ]] || { echo "Error: no private D-Bus for the flatpak install" >&2; exit 1; }
trap 'kill "${bus_pid}" 2> /dev/null || true' EXIT
export DBUS_SYSTEM_BUS_ADDRESS="${bus}"
flatpak install --user -y --noninteractive "${flatpak_file}"
cd "$(mktemp -d)"
flatpak run --user "${app_id}" --version
flatpak run --user "${app_id}" --check_resources
