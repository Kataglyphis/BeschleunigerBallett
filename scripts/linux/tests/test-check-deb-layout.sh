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
# The C and C++ runtime for older hosts, with the list that the build writes for it.
private=usr/lib/beschleunigerballett
runtime=("${private}/BeschleunigerBallett" "${private}/libstdc++.so.6" "${private}/libgcc_s.so.1" "${private}/ld-linux-x86-64.so.2" "${private}/glibc/libc.so.6")
glibc_source=https://launchpad.net/ubuntu/+source/glibc/2.43-2ubuntu2.9
notices="${licenses}/runtime"
write_runtime_list() {
  mkdir -p "$1/${notices}/third-party/deb-libc6"
  printf 'terms\n' > "$1/${notices}/third-party/deb-libc6/copyright"
  printf 'libc6\n  Source: %s\nGCC runtime libraries\n  Source: https://gcc.example/gcc-16.2.0.tar.xz\n' "${glibc_source}" > "$1/${notices}/THIRD-PARTY-NOTICES.txt"
  cat > "$1/${notices}/third-party-inventory.json" <<JSON
{"version": 1, "components": [
  {"id": "deb-libc6", "version": "2.43-2ubuntu2.9", "license": "see copyright", "source": "${glibc_source}",
   "files": ["${private#usr/}/ld-linux-x86-64.so.2", "${private#usr/}/glibc/libc.so.6"], "texts": ["${notices#usr/}/third-party/deb-libc6/copyright"]},
  {"id": "gcc-runtime", "version": "16.2.0", "license": "GPL-3.0-or-later WITH GCC-exception-3.1", "source": "https://gcc.example/gcc-16.2.0.tar.xz",
   "files": ["${private#usr/}/libgcc_s.so.1", "${private#usr/}/libstdc++.so.6"], "texts": ["${licenses#usr/}/LICENSE"]}
]}
JSON
}
# <component>/<file>=<source> for every text.
sed "s|=|=${repo}/|" "${repo}/licenses/third-party-licenses.txt" > "${work}/texts"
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
  write_runtime_list "${root}"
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
# change_list NAME SED: the good package with a changed runtime list.
change_list() {
  make_deb "$1"
  sed -i "$2" "${work}/$1/${notices}/third-party-inventory.json"
  dpkg-deb --root-owner-group -b "${work}/$1" "${work}/$1.deb" > /dev/null || exit 1
}
change_list no-glibc-source "s|\"${glibc_source}\"|\"\"|"
change_list no-gcc-source 's|"https://gcc.example/gcc-16.2.0.tar.xz"|""|'
change_list other-source 's|/gcc-16.2.0.tar.xz|/gcc-1.tar.xz|'
make_deb no-glibc-license
: > "${work}/no-glibc-license/${notices}/third-party/deb-libc6/copyright"
dpkg-deb --root-owner-group -b "${work}/no-glibc-license" "${work}/no-glibc-license.deb" > /dev/null || exit 1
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
t_assert_contains "${out}" "FAIL  missing or empty ${notices#usr/}/third-party/deb-libc6/copyright"
t_assert_contains "${out}" '1 layout check(s) failed'
for case in no-glibc-source:deb-libc6 no-gcc-source:gcc-runtime other-source:gcc-runtime; do
  t_case "a GNU library without the source of its version fails (${case%:*})"
  out="$(bash "${gate}" "${work}/${case%:*}.deb" 2>&1)"
  t_assert_contains "${out}" "FAIL  ${case#*:} names no source of its version"
  t_assert_contains "${out}" '1 layout check(s) failed'
done
t_case "a bundled library that the list does not name fails"
out="$(bash "${gate}" "${work}/unlisted-library.deb" 2>&1)"
t_assert_contains "${out}" 'libfoo.so.1 is in no list of the package'
t_assert_contains "${out}" '1 layout check(s) failed'
t_summary
