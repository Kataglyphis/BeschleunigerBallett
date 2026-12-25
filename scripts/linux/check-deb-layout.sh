#!/usr/bin/env bash
# check-deb-layout.sh <package.deb>: the desktop entry, AppStream file and icon sit where desktops look, and no build-time file ships.
set -euo pipefail

deb="${1:?usage: check-deb-layout.sh <package.deb>}"
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${repo_root}/scripts/linux/lib/antfrastructure.sh"
license_verifier="$(antfrastructure_path linux/scripts/verify_package_license.py)"
# Field 6 is the path; a symlink's " -> target" follows it.
listing="$(dpkg-deb -c "${deb}" | awk '{print $6}')"
fails=0

for required in \
  ./usr/bin/BeschleunigerBallett \
  ./usr/share/applications/BeschleunigerBallett.desktop \
  ./usr/share/metainfo/de.jonasheinle.BeschleunigerBallett.appdata.xml \
  ./usr/share/licenses/BeschleunigerBallett/LICENSE \
  ./usr/share/icons/hicolor/256x256/apps/BeschleunigerBallett.png; do
  if ! grep -qxF "${required}" <<< "${listing}"; then
    printf 'FAIL  missing %s\n' "${required}"
    fails=$((fails + 1))
  fi
done

if ! python3 "${license_verifier}" "${deb}" \
  --require "usr/share/licenses/BeschleunigerBallett/LICENSE=${repo_root}/LICENSE" \
  --require "usr/Resources/Models/crytek-sponza/CC-BY-3.0.txt=${repo_root}/licenses/CC-BY-3.0.txt" \
  --require "usr/Resources/Models/crytek-sponza/crytek-sponza.NOTICE=${repo_root}/licenses/crytek-sponza.NOTICE"; then
  printf 'FAIL  an installed project or scene license text is missing or altered\n'
  fails=$((fails + 1))
fi

# The checkout holds every mapped source; the FetchContent and Cargo texts are checked by presence and the bridge's own entry.
licenses=usr/share/licenses/BeschleunigerBallett
third_party_rules=(--require "${licenses}/cargo/kataglyphis_cxx_bridge@*/workspace/LICENSE=${repo_root}/third_party/OxidANT/LICENSE")
while IFS='=' read -r installed source; do
  third_party_rules+=(--require "${licenses}/third_party/${installed}=${repo_root}/${source}")
done < "${repo_root}/licenses/third-party-licenses.txt"
if ! python3 "${license_verifier}" "${deb}" "${third_party_rules[@]}"; then
  printf 'FAIL  an installed third-party license text is missing or altered\n'
  fails=$((fails + 1))
fi
for required in "./${licenses}/third_party/abseil/LICENSE" "./${licenses}/cargo/manifest.json"; do
  if ! grep -qxF "${required}" <<< "${listing}"; then
    printf 'FAIL  missing %s\n' "${required}"
    fails=$((fails + 1))
  fi
done

# A relative usr/share under the /usr prefix doubles it.
stray="$(grep -E '^\./usr/usr/' <<< "${listing}" || true)"
if [[ -n "${stray}" ]]; then
  printf 'FAIL  files under /usr/usr:\n%s\n' "${stray}"
  fails=$((fails + 1))
fi
# A vendored library's install rules: the hub's install-tree rule, which Build-Windows.ps1's bundle takes too.
tree="$(mktemp -d)"
trap 'rm -rf "${tree}"' EXIT
dpkg-deb -x "${deb}" "${tree}"
if ! bash "$(antfrastructure_path linux/scripts/06-packaging/check-install-tree.sh)" "${tree}"; then
  fails=$((fails + 1))
fi
# The build lists each library it brings for older hosts; GNU code needs the source of the shipped version.
if ! python3 -I - "${tree}/usr" "${licenses#usr/}/runtime" "$(antfrastructure_path linux/scripts/06-packaging)" <<'PY'; then
import json
import sys
from pathlib import Path

root, notices = Path(sys.argv[1]), Path(sys.argv[1], sys.argv[2])
sys.path.insert(0, sys.argv[3])
from third_party_notices_core import SOURCE_LICENSE
from third_party_notices_tree import shipped_binaries

errors = []
inventory = notices / "third-party-inventory.json"
components = json.loads(inventory.read_text(encoding="utf-8"))["components"] if inventory.is_file() else []
listing = notices / "THIRD-PARTY-NOTICES.txt"
listed_lines = listing.read_text(encoding="utf-8").splitlines() if listing.is_file() else []
listed = {file for item in components for file in item["files"]}
for binary in shipped_binaries(root, "linux"):
    name = binary.relative_to(root).as_posix()
    if binary.name != "BeschleunigerBallett" and name not in listed:
        errors.append(f"{name} is in no list of the package")
for item in components:
    if not item["texts"]:
        errors.append(f"{item['id']} has no license text")
    errors += [f"missing or empty {text}" for text in item["texts"] if not (root / text).is_file() or not (root / text).stat().st_size]
    named = item["id"].startswith("deb-") or SOURCE_LICENSE.search(item["license"])
    if named and not (item["version"] and item["source"] and f"  Source: {item['source']}" in listed_lines):
        errors.append(f"{item['id']} names no source of its version")
for error in errors:
    print(f"FAIL  {error}")
sys.exit(bool(errors))
PY
  fails=$((fails + 1))
fi

if [[ "${fails}" -gt 0 ]]; then
  printf '%s: %d layout check(s) failed\n' "${deb##*/}" "${fails}"
  exit 1
fi
printf '%s: desktop integration under /usr/share, no build-time files\n' "${deb##*/}"
