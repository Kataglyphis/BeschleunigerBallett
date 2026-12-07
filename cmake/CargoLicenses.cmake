# The C++ bridge's crate graph for the target Corrosion builds; the hub stager fails on an unreviewed source.
get_filename_component(_myproject_cargo_license_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
# FindRust keeps Rust_CARGO and Rust_CARGO_TARGET in third_party/'s scope; its *_CACHED copies are global.
if(NOT Rust_CARGO_CACHED OR NOT Rust_CARGO_TARGET_CACHED)
  message(
    FATAL_ERROR
      "CargoLicenses.cmake needs Corrosion's Rust_CARGO_CACHED and Rust_CARGO_TARGET_CACHED; include it after Corrosion."
  )
endif()
set(_myproject_oxidant "${_myproject_cargo_license_root}/third_party/OxidANT")
set(_myproject_cargo_licenses "${PROJECT_BINARY_DIR}/cargo-licenses")
include(CargoLicenseStager)
# No GPU, window, GUI, async, media or ONNX crate: one would bring ~260 packages. Raise the budget only when reviewed.
kataglyphis_cargo_license_command(
  _myproject_cargo_stager
  WORKSPACE
  "${_myproject_oxidant}"
  ROOT_PACKAGE
  kataglyphis_cxx_bridge
  TARGET
  "${Rust_CARGO_TARGET_CACHED}"
  POLICY
  "${_myproject_oxidant}/packaging/cargo-license-policy.json"
  OUTPUT_DIR
  "${_myproject_cargo_licenses}"
  FORBID
  "wgpu*"
  "naga*"
  "winit*"
  "egui*"
  "tokio*"
  "gstreamer*"
  ort
  "ort-*"
  MAX_RUNTIME_PACKAGES
  62)
add_custom_command(
  OUTPUT "${_myproject_cargo_licenses}/manifest.json"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_myproject_cargo_licenses}"
  # Every platform's crates: Cargo resolves the host's build dependencies too, and this may run before Corrosion's build.
  COMMAND "${Rust_CARGO_CACHED}" fetch --locked --manifest-path "${_myproject_oxidant}/Cargo.toml"
  COMMAND ${_myproject_cargo_stager}
  DEPENDS "${_myproject_oxidant}/Cargo.lock" "${_myproject_oxidant}/packaging/cargo-license-policy.json"
  VERBATIM)
add_custom_target(myproject_cargo_licenses ALL DEPENDS "${_myproject_cargo_licenses}/manifest.json")
install(DIRECTORY "${_myproject_cargo_licenses}/" DESTINATION "share/licenses/${PROJECT_NAME}/cargo")
