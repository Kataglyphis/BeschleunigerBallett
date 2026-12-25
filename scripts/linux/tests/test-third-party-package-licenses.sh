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

t_case 'only a Linux package carries the texts of the C and C++ runtime'
t_assert_ok "${python}" -I "$(antfrastructure_path linux/scripts/06-packaging/third_party_notices_catalogue.py)" \
  "${root}/licenses/linux-runtime.json" "${work}/runtime" --platform linux
rules=()
while IFS= read -r text; do
  rules+=(--require "${licenses}/third_party/${text}=${work}/runtime/${text}")
done < <(find "${work}/runtime" -type f -printf '%P\n')
for system in Linux Windows; do
  fixture "${work}/${system}" "${root}/cmake/ThirdPartyLicenses.cmake"
  t_assert_ok configure "${work}/${system}" "-DCMAKE_SYSTEM_NAME=${system}" "-DPython3_EXECUTABLE=${python}"
  t_assert_ok cpack --config "${work}/${system}/build/CPackConfig.cmake" -G ZIP -B "${work}/${system}/dist"
done
t_assert_ok "${python}" "${verifier}" "${work}/Linux/dist/third-party.zip" "${rules[@]}"
names() { "${python}" -c 'import sys, zipfile; print(*zipfile.ZipFile(sys.argv[1]).namelist(), sep="\n")' "$1"; }
t_assert_contains "$(names "${work}/Linux/dist/third-party.zip")" 'third_party/gcc-runtime/COPYING.RUNTIME'
t_assert_eq "$(names "${work}/Windows/dist/third-party.zip" | grep -cE 'third_party/(gcc-runtime|glibc)/')" 0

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
