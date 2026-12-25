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
# The hub's reader refuses a bundled library without a row and writes each row's texts, which the package has to carry.
runtime_texts="${tree}/usr/runtime-notices"
if python3 -I "$(antfrastructure_path linux/scripts/06-packaging/third_party_notices_tree.py)" \
  --manifest "${repo_root}/licenses/linux-runtime.json" --root "${tree}/usr" --dest "${runtime_texts}" --platform linux \
  --repo "${repo_root}" --project BeschleunigerBallett --project-license "${licenses#usr/}/LICENSE"; then
  while IFS= read -r text; do
    if ! cmp -s "${runtime_texts}/third-party/${text}" "${tree}/${licenses}/third_party/${text}"; then
      printf 'FAIL  missing or altered %s\n' "${licenses}/third_party/${text}"
      fails=$((fails + 1))
    fi
  done < <(find "${runtime_texts}/third-party" -type f -printf '%P\n')
else
  printf 'FAIL  a bundled library has no row in licenses/linux-runtime.json\n'
  fails=$((fails + 1))
fi

if [[ "${fails}" -gt 0 ]]; then
  printf '%s: %d layout check(s) failed\n' "${deb##*/}" "${fails}"
  exit 1
fi
printf '%s: desktop integration under /usr/share, no build-time files\n' "${deb##*/}"
