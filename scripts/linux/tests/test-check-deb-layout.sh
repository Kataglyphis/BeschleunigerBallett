#!/usr/bin/env bash
# test-check-deb-layout.sh: check-deb-layout.sh against synthetic .debs, one per way the layout broke or could break.
set -u

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${here}/../lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck source=third_party/ANTfrastructure/linux/scripts/lib/test-harness.sh
source "${_harness}"
gate="${here}/../check-deb-layout.sh"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

repo="$(cd "${here}/../../.." && pwd)"
licenses=usr/share/licenses/BeschleunigerBallett
bridge="${licenses}/cargo/kataglyphis_cxx_bridge@3.0.0/workspace/LICENSE"
third_party=("${licenses}/third_party/abseil/LICENSE" "${licenses}/cargo/manifest.json" "${bridge}")
# The C and C++ runtime for older hosts, with the texts that the build takes from the hub's catalogue.
private=usr/lib/beschleunigerballett
runtime=("${private}/BeschleunigerBallett" "${private}/libstdc++.so.6" "${private}/libgcc_s.so.1" "${private}/ld-linux-x86-64.so.2" "${private}/glibc/libc.so.6")
python3 -I "$(antfrastructure_path linux/scripts/06-packaging/third_party_notices_catalogue.py)" \
  "${repo}/licenses/linux-runtime.json" "${work}/runtime" --platform linux > /dev/null || exit 1
# <component>/<file>=<source> for every text.
sed "s|=|=${repo}/|" "${repo}/licenses/third-party-licenses.txt" > "${work}/texts"
find "${work}/runtime" -type f -printf "%P=${work}/runtime/%P\n" >> "${work}/texts"
while IFS='=' read -r installed _; do third_party+=("${licenses}/third_party/${installed}"); done < "${work}/texts"

# Builds <name>.deb from the good layout plus extra paths (+path) minus removed ones (-path).
make_deb() {
  local name="$1" root="${work}/$1" entry
  shift
  mkdir -p "${root}/DEBIAN"
  printf 'Package: beschleunigerballett\nVersion: 1.0\nArchitecture: all\nMaintainer: t <t@t>\nDescription: t\n' > "${root}/DEBIAN/control"
  for entry in usr/bin/BeschleunigerBallett usr/share/applications/BeschleunigerBallett.desktop \
    usr/share/metainfo/de.jonasheinle.BeschleunigerBallett.appdata.xml usr/share/icons/hicolor/256x256/apps/BeschleunigerBallett.png \
    usr/share/licenses/BeschleunigerBallett/LICENSE usr/Resources/Models/crytek-sponza/CC-BY-3.0.txt \
    usr/Resources/Models/crytek-sponza/crytek-sponza.NOTICE \
    "${runtime[@]}" "${third_party[@]}" "$@"; do
    case "${entry}" in
      -*) rm -f "${root}/${entry#-}" ;;
      "${private}"/* | "+${private}"/*) mkdir -p "$(dirname "${root}/${entry#+}")" && printf '\177ELF' > "${root}/${entry#+}" ;;
      *) mkdir -p "$(dirname "${root}/${entry#+}")" && printf 'x' > "${root}/${entry#+}" ;;
    esac
  done
  if [[ -f "${root}/usr/share/licenses/BeschleunigerBallett/LICENSE" ]]; then
    cp "${here}/../../../LICENSE" "${root}/usr/share/licenses/BeschleunigerBallett/LICENSE"
  fi
  for text in CC-BY-3.0.txt crytek-sponza.NOTICE; do
    if [[ -f "${root}/usr/Resources/Models/crytek-sponza/${text}" ]]; then
      cp "${here}/../../../licenses/${text}" "${root}/usr/Resources/Models/crytek-sponza/${text}"
    fi
  done
  while IFS='=' read -r installed source; do
    if [[ -f "${root}/${licenses}/third_party/${installed}" ]]; then
      cp "${source}" "${root}/${licenses}/third_party/${installed}"
    fi
  done < "${work}/texts"
  if [[ -f "${root}/${bridge}" ]]; then cp "${repo}/third_party/OxidANT/LICENSE" "${root}/${bridge}"; fi
  dpkg-deb --root-owner-group -b "${root}" "${work}/${name}.deb" > /dev/null || exit 1
}

make_deb good
make_deb doubled +usr/usr/share/applications/BeschleunigerBallett.desktop -usr/share/applications/BeschleunigerBallett.desktop
make_deb glfw-headers +usr/include/GLFW/glfw3.h
make_deb glfw-static +usr/lib/libglfw3.a
make_deb glfw-config +usr/lib/cmake/glfw3/glfw3Config.cmake
make_deb no-icon -usr/share/icons/hicolor/256x256/apps/BeschleunigerBallett.png
make_deb no-license -usr/share/licenses/BeschleunigerBallett/LICENSE
make_deb wrong-license
printf 'incorrect license\n' > "${work}/wrong-license/usr/share/licenses/BeschleunigerBallett/LICENSE"
dpkg-deb --root-owner-group -b "${work}/wrong-license" "${work}/wrong-license.deb" > /dev/null || exit 1
make_deb no-scene-license -usr/Resources/Models/crytek-sponza/CC-BY-3.0.txt
make_deb no-scene-notice -usr/Resources/Models/crytek-sponza/crytek-sponza.NOTICE
make_deb no-glfw-license "-${licenses}/third_party/glfw/LICENSE.md"
make_deb no-font-license "-${licenses}/third_party/imgui-fonts/OFL-1.1.txt"
make_deb no-abseil-license "-${licenses}/third_party/abseil/LICENSE"
make_deb no-cargo-manifest "-${licenses}/cargo/manifest.json"
make_deb no-bridge-license "-${bridge}"
make_deb no-glibc-license "-${licenses}/third_party/glibc/LICENSES"
make_deb unlisted-library "+${private}/libfoo.so.1"
make_deb wrong-imgui-license
printf 'incorrect license\n' > "${work}/wrong-imgui-license/${licenses}/third_party/imgui/LICENSE.txt"
dpkg-deb --root-owner-group -b "${work}/wrong-imgui-license" "${work}/wrong-imgui-license.deb" > /dev/null || exit 1
make_deb wrong-scene-license
printf 'incorrect license\n' > "${work}/wrong-scene-license/usr/Resources/Models/crytek-sponza/CC-BY-3.0.txt"
dpkg-deb --root-owner-group -b "${work}/wrong-scene-license" "${work}/wrong-scene-license.deb" > /dev/null || exit 1

t_case "the good layout passes"
t_assert_rc 0 bash "${gate}" "${work}/good.deb"
t_case "a desktop entry under /usr/usr fails"
t_assert_rc 1 bash "${gate}" "${work}/doubled.deb"
t_case "GLFW's headers fail"
t_assert_rc 1 bash "${gate}" "${work}/glfw-headers.deb"
t_case "GLFW's static library fails"
t_assert_rc 1 bash "${gate}" "${work}/glfw-static.deb"
t_case "GLFW's CMake package fails"
t_assert_rc 1 bash "${gate}" "${work}/glfw-config.deb"
t_case "a missing icon fails"
t_assert_rc 1 bash "${gate}" "${work}/no-icon.deb"
t_case "a missing project license fails"
t_assert_rc 1 bash "${gate}" "${work}/no-license.deb"
t_case "a modified project license fails"
t_assert_rc 1 bash "${gate}" "${work}/wrong-license.deb"
t_case "a missing scene license fails"
t_assert_rc 1 bash "${gate}" "${work}/no-scene-license.deb"
t_case "a missing scene notice fails"
t_assert_rc 1 bash "${gate}" "${work}/no-scene-notice.deb"
t_case "a modified scene license fails"
t_assert_rc 1 bash "${gate}" "${work}/wrong-scene-license.deb"
for case in no-glfw-license no-font-license no-abseil-license no-cargo-manifest no-bridge-license wrong-imgui-license; do
  t_case "a package without its third-party text fails (${case})"
  t_assert_rc 1 bash "${gate}" "${work}/${case}.deb"
done
t_case "a package without a text of the C library it carries fails"
out="$(bash "${gate}" "${work}/no-glibc-license.deb" 2>&1)"
t_assert_contains "${out}" "FAIL  missing or altered ${licenses}/third_party/glibc/LICENSES"
t_assert_contains "${out}" '1 layout check(s) failed'
t_case "a bundled library without a row fails"
out="$(bash "${gate}" "${work}/unlisted-library.deb" 2>&1)"
t_assert_contains "${out}" 'libfoo.so.1'
t_assert_contains "${out}" '1 layout check(s) failed'
t_summary
