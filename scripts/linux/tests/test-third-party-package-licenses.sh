#!/usr/bin/env bash
# Packs the third-party and Cargo license install rules into real ZIPs; it does not prove which code the engine links.
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "${here}/../../.." && pwd)"
# shellcheck source=scripts/linux/lib/antfrastructure.sh
source "${here}/../lib/antfrastructure.sh"
_harness="$(antfrastructure_path linux/scripts/lib/test-harness.sh)" || exit 1
# shellcheck disable=SC1090
source "${_harness}"
verifier="$(antfrastructure_path linux/scripts/verify_package_license.py)" || exit 1
python="$(command -v python3 || command -v python)"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT
licenses=share/licenses/BeschleunigerBallett
# A Windows CMake reads Git Bash paths only in mixed form.
native() { if command -v cygpath > /dev/null; then cygpath -m "$1"; else printf '%s' "$1"; fi; }

t_case 'the project build installs the third-party and Cargo texts'
t_assert_contains "$(cat "${root}/CMakeLists.txt")" 'include(cmake/ThirdPartyLicenses.cmake)'
t_assert_contains "$(cat "${root}/CMakeLists.txt")" 'include(cmake/CargoLicenses.cmake)'

t_case 'CPackCommon loads at the top level, so its closure scripts are not empty in the install rules'
cpack_first() { awk '/^include\(CPackCommon\)/ { seen = 1 } /^add_subdirectory\(Src\)/ { exit !seen }' "$1"; }
t_assert_ok cpack_first "${root}/CMakeLists.txt"
grep -v '^include(CPackCommon)' "${root}/CMakeLists.txt" > "${work}/CMakeLists.mutant"
t_assert_fails cpack_first "${work}/CMakeLists.mutant"

# BeschleunigerBallett with abseil taken from a local directory instead of its repository.
fixture() {
  local dir="$1" module="$2"
  mkdir -p "${dir}/abseil"
  printf 'abseil license\n' > "${dir}/abseil/LICENSE"
  cat > "${dir}/CMakeLists.txt" <<CMAKE
cmake_minimum_required(VERSION 3.24)
project(BeschleunigerBallett NONE)
include(FetchContent)
FetchContent_Declare(abseil-cpp GIT_REPOSITORY https://invalid.example/abseil.git)
FetchContent_MakeAvailable(abseil-cpp)
include("$(native "${module}")")
set(CPACK_PACKAGE_FILE_NAME third-party)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)
CMAKE
}
configure() {
  cmake -S "$1" -B "$1/build" "-DFETCHCONTENT_SOURCE_DIR_ABSEIL-CPP=$1/abseil" "${@:2}"
}

t_case 'every mapped text and abseil reach a real package unchanged'
fixture "${work}/tp" "${root}/cmake/ThirdPartyLicenses.cmake"
t_assert_ok configure "${work}/tp"
t_assert_ok cpack --config "${work}/tp/build/CPackConfig.cmake" -G ZIP -B "${work}/tp/dist"
rules=(--require "${licenses}/third_party/abseil/LICENSE=${work}/tp/abseil/LICENSE")
while IFS='=' read -r installed source; do
  rules+=(--require "${licenses}/third_party/${installed}=${root}/${source}")
done < "${root}/licenses/third-party-licenses.txt"
t_assert_ok "${python}" "${verifier}" "${work}/tp/dist/third-party.zip" "${rules[@]}"

t_case 'only a Linux package lists the C and C++ runtime, with the source of the shipped version'
t_assert_eq "$(grep -A1 -xF 'include("${CMAKE_CURRENT_LIST_DIR}/RuntimeNotices.cmake")' "${root}/cmake/CPackOptions.cmake" | tail -n 1)" \
  'myproject_install_runtime_notices()'
closure_first() { awk '/^kataglyphis_install_linux_closure/ { seen = 1 } /^myproject_install_runtime_notices/ { exit !seen }' "$1"; }
t_assert_ok closure_first "${root}/cmake/CPackOptions.cmake"
# The stand-ins for dpkg know one package; its copyright file is the image's.
mkdir -p "${work}/distro" "${work}/doc/libc6"
printf 'terms of libc6\n' > "${work}/doc/libc6/copyright"
for file in libc.so.6 ld-linux-x86-64.so.2; do printf '\177ELF' > "${work}/distro/${file}"; done
printf '#!/usr/bin/env bash\nprintf "libc6:amd64: %%s\\n" "$2"\n' > "${work}/fake-dpkg"
printf '#!/usr/bin/env bash\nprintf "2.43-2ubuntu2.9 glibc 2.43-2ubuntu2.9"\n' > "${work}/fake-dpkg-query"
chmod +x "${work}/fake-dpkg" "${work}/fake-dpkg-query"
# runtime_package NAME SYSTEM LIBRARY...: a ZIP with the engine, the libraries and the notices that the install rule writes for them.
runtime_package() {
  local dir="${work}/$1" system="$2" file dir_native
  mkdir -p "${dir}/tree/private"
  dir_native="$(native "${dir}")"
  for file in BeschleunigerBallett "${@:3}"; do printf '\177ELF' > "${dir}/tree/private/${file}"; done
  cat > "${dir}/CMakeLists.txt" <<CMAKE
cmake_minimum_required(VERSION 3.24)
project(BeschleunigerBallett NONE)
install(FILES "$(native "${root}")/LICENSE" DESTINATION ${licenses})
install(DIRECTORY "${dir_native}/tree/private" DESTINATION lib)
include("$(native "${root}")/cmake/RuntimeNotices.cmake")
myproject_install_runtime_notices(--search "$(native "${work}")/distro" --dpkg "$(native "${work}")/fake-dpkg"
  --dpkg-query "$(native "${work}")/fake-dpkg-query" --doc-root "$(native "${work}")/doc")
set(CPACK_PACKAGE_FILE_NAME runtime)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)
CMAKE
  cmake -S "${dir}" -B "${dir}/build" "-DCMAKE_SYSTEM_NAME=${system}" -DCMAKE_SYSTEM_PROCESSOR=none "-DPython3_EXECUTABLE=${python}" || return 1
  cpack --config "${dir}/build/CPackConfig.cmake" -G ZIP -B "${dir}/dist"
}
names() { "${python}" -c 'import sys, zipfile; print(*zipfile.ZipFile(sys.argv[1]).namelist(), sep="\n")' "$1"; }
t_assert_ok runtime_package runtime-linux Linux libstdc++.so.6 libgcc_s.so.1 libc.so.6 ld-linux-x86-64.so.2
t_assert_ok runtime_package runtime-windows Windows
t_assert_eq "$(names "${work}/runtime-windows/dist/runtime.zip" | grep -c '/runtime/')" 0
t_assert_ok "${python}" - "${work}/runtime-linux/dist/runtime.zip" "${licenses}/runtime" <<'PY'
import json
import sys
import zipfile

package = zipfile.ZipFile(sys.argv[1])
notices = package.read(f"{sys.argv[2]}/THIRD-PARTY-NOTICES.txt").decode()
listed = {item["id"]: item for item in json.loads(package.read(f"{sys.argv[2]}/third-party-inventory.json"))["components"]}
assert listed["gcc-runtime"]["files"] == ["lib/private/libgcc_s.so.1", "lib/private/libstdc++.so.6"], listed
assert listed["deb-libc6"]["files"] == ["lib/private/ld-linux-x86-64.so.2", "lib/private/libc.so.6"], listed
assert set(listed) == {"deb-libc6", "gcc-runtime"}
for item in listed.values():
    assert item["version"] and item["version"] in item["source"], item
    assert f"  Source: {item['source']}\n" in notices, item
    assert item["texts"] and all(package.read(text) for text in item["texts"]), item
PY
t_case 'a runtime library that no row and no Debian package names stops the package'
t_assert_fails runtime_package runtime-unknown Linux libmystery.so.1

t_case "nothing here repeats an answer or a text of the hub's license catalogue"
t_assert_ok "${python}" "$(antfrastructure_path linux/scripts/verify_native_licenses.py)" "${root}/licenses/linux-runtime.json" \
  --texts "${root}/licenses"

t_case 'each font text is the one that the notice records'
while IFS='=' read -r installed source; do
  if [[ "${installed}" != imgui-fonts/*.txt ]]; then continue; fi
  recorded="$(grep -A1 "^${installed#*/}: " "${root}/licenses/imgui-fonts.NOTICE" | sed -n 's/^  SHA-256: //p')"
  t_assert_eq "$(sha256sum < "${root}/${source}" | cut -d' ' -f1)" "${recorded}"
done < "${root}/licenses/third-party-licenses.txt"

t_case 'a missing FetchContent license fails the configure'
fixture "${work}/no-abseil" "${root}/cmake/ThirdPartyLicenses.cmake"
rm "${work}/no-abseil/abseil/LICENSE"
t_assert_fails configure "${work}/no-abseil"

t_case 'a mapping whose name differs from its source, or whose source is missing, fails the configure'
for line in 'glfw/LICENSE=third_party/GLFW/LICENSE.md' 'glfw/LICENSE.md=third_party/GLFW/MISSING/LICENSE.md'; do
  mkdir -p "${work}/map/cmake" "${work}/map/licenses"
  cp "${root}/cmake/ThirdPartyLicenses.cmake" "${work}/map/cmake/"
  printf '%s\n' "${line}" > "${work}/map/licenses/third-party-licenses.txt"
  mkdir -p "${work}/map/third_party/GLFW"
  printf 'zlib\n' >"${work}/map/third_party/GLFW/LICENSE.md"
  fixture "${work}/map/project-${#line}" "${work}/map/cmake/ThirdPartyLicenses.cmake"
  t_assert_fails configure "${work}/map/project-${#line}" -DCMAKE_SYSTEM_NAME=Windows
done

t_case 'the C++ bridge crate texts reach a real package'
t_skip_unless 'cargo' command -v cargo
case "$(uname -m)" in aarch64 | arm64) target=aarch64-unknown-linux-gnu ;; *) target=x86_64-unknown-linux-gnu ;; esac
# Corrosion's FindRust runs in third_party/: plain names stay in that scope, the *_CACHED copies are global.
mkdir -p "${work}/cargo/rust"
cat > "${work}/cargo/rust/CMakeLists.txt" <<CMAKE
set(Rust_CARGO cargo)
set(Rust_CARGO_TARGET ${target})
set(Rust_CARGO_CACHED cargo CACHE INTERNAL "")
set(Rust_CARGO_TARGET_CACHED ${target} CACHE INTERNAL "")
CMAKE
cat > "${work}/cargo/CMakeLists.txt" <<CMAKE
cmake_minimum_required(VERSION 3.24)
project(BeschleunigerBallett NONE)
add_subdirectory(rust)
list(APPEND CMAKE_MODULE_PATH "$(native "${root}")/third_party/ANTfrastructure/cmake")
include("$(native "${root}")/cmake/CargoLicenses.cmake")
set(CPACK_PACKAGE_FILE_NAME cargo)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)
CMAKE
t_assert_ok cmake -S "${work}/cargo" -B "${work}/cargo/build" "-DPython3_EXECUTABLE=${python}"
t_assert_ok cmake --build "${work}/cargo/build"
t_assert_ok cpack --config "${work}/cargo/build/CPackConfig.cmake" -G ZIP -B "${work}/cargo/dist"
t_assert_ok "${python}" "${verifier}" "${work}/cargo/dist/cargo.zip" \
  --require "${licenses}/cargo/manifest.json=$(native "${work}")/cargo/build/cargo-licenses/manifest.json" \
  --require "${licenses}/cargo/kataglyphis_cxx_bridge@*/workspace/LICENSE=$(native "${root}")/third_party/OxidANT/LICENSE"
t_summary
