include(FetchContent)

function(_myproject_collect_targets_recursive dir out_var)
  get_property(
    _dir_targets
    DIRECTORY "${dir}"
    PROPERTY BUILDSYSTEM_TARGETS)
  set(_targets ${_dir_targets})

  get_property(
    _subdirs
    DIRECTORY "${dir}"
    PROPERTY SUBDIRECTORIES)
  foreach(_subdir IN LISTS _subdirs)
    _myproject_collect_targets_recursive("${_subdir}" _subdir_targets)
    list(APPEND _targets ${_subdir_targets})
  endforeach()

  set(${out_var}
      "${_targets}"
      PARENT_SCOPE)
endfunction()

function(_myproject_add_system_interface_library target)
  add_library(${target} INTERFACE)
  target_include_directories(${target} SYSTEM INTERFACE ${ARGN})
endfunction()

function(
  _myproject_set_cache_bool
  variable
  value
  description)
  set(${variable}
      ${value}
      CACHE BOOL "${description}")
endfunction()

function(
  _myproject_force_cache_bool
  variable
  value
  description)
  set(${variable}
      ${value}
      CACHE BOOL "${description}" FORCE)
endfunction()

function(
  _myproject_force_cache_string
  variable
  value
  description)
  set(${variable}
      "${value}"
      CACHE STRING "${description}" FORCE)
endfunction()

function(_myproject_collect_external_targets out_var)
  _myproject_collect_targets_recursive("${CMAKE_CURRENT_BINARY_DIR}" _external_targets)
  set(${out_var}
      "${_external_targets}"
      PARENT_SCOPE)
endfunction()

function(_myproject_set_msvc_runtime_if_linkable target runtime_library)
  if(NOT TARGET "${target}")
    return()
  endif()

  get_target_property(_target_type "${target}" TYPE)
  if(_target_type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()

  set_property(TARGET "${target}" PROPERTY MSVC_RUNTIME_LIBRARY "${runtime_library}")
endfunction()

function(_myproject_resolve_kompute_vulkan_version out_var)
  if(DEFINED Vulkan_VERSION)
    set(_myproject_kompute_vulkan_version "${Vulkan_VERSION}")
  elseif(
    DEFINED VULKAN_VERSION_MAJOR
    AND DEFINED VULKAN_VERSION_MINOR
    AND DEFINED VULKAN_VERSION_PATCH)
    set(_myproject_kompute_vulkan_version "${VULKAN_VERSION_MAJOR}.${VULKAN_VERSION_MINOR}.${VULKAN_VERSION_PATCH}")
  elseif(
    DEFINED Vulkan_VERSION_MAJOR
    AND DEFINED Vulkan_VERSION_MINOR
    AND DEFINED Vulkan_VERSION_PATCH)
    set(_myproject_kompute_vulkan_version "${Vulkan_VERSION_MAJOR}.${Vulkan_VERSION_MINOR}.${Vulkan_VERSION_PATCH}")
  else()
    set(_myproject_kompute_vulkan_version "1.4.328.1")
  endif()

  set(${out_var}
      "${_myproject_kompute_vulkan_version}"
      PARENT_SCOPE)
endfunction()

function(_myproject_resolve_kompute_vulkan_header_tag out_var kompute_vulkan_version)
  string(
    REGEX MATCH
          "^([0-9]+)\\.([0-9]+)\\.([0-9]+)"
          _myproject_kompute_vulkan_semver
          "${kompute_vulkan_version}")
  if(_myproject_kompute_vulkan_semver)
    set(_myproject_kompute_header_tag "v${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
  else()
    set(_myproject_kompute_header_tag "v1.3.231")
  endif()

  set(${out_var}
      "${_myproject_kompute_header_tag}"
      PARENT_SCOPE)
endfunction()

macro(_myproject_configure_kompute_vulkan)
  set(KOMPUTE_OPT_BUILD_EXAMPLES OFF)
  set(KOMPUTE_OPT_BUILD_TESTS OFF)

  # Determine Vulkan version dynamically, falling back to the previous constant if nothing is detected.
  set(KOMPUTE_OPT_USE_VULKAN_VERSION
      ""
      CACHE STRING "Override the Vulkan version Kompute requests.")
  if(KOMPUTE_OPT_USE_VULKAN_VERSION STREQUAL "")
    _myproject_resolve_kompute_vulkan_version(_myproject_kompute_vulkan_version)
    set(KOMPUTE_OPT_USE_VULKAN_VERSION "${_myproject_kompute_vulkan_version}")
  else()
    message(STATUS "Kompute Vulkan version overridden to ${KOMPUTE_OPT_USE_VULKAN_VERSION}")
  endif()

  set(KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG_OVERRIDE
      ""
      CACHE STRING "Optional manual override for the built-in Vulkan-Headers tag Kompute uses (for example v1.4.328).")

  if(KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG_OVERRIDE STREQUAL "")
    _myproject_resolve_kompute_vulkan_header_tag(_myproject_kompute_header_tag "${KOMPUTE_OPT_USE_VULKAN_VERSION}")
    _myproject_force_cache_string(KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG "${_myproject_kompute_header_tag}"
                                  "Resolved Vulkan-Headers tag Kompute uses.")
    message(
      STATUS "Kompute Vulkan-Headers tag set from detected Vulkan version: ${KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG}")
  else()
    _myproject_force_cache_string(
      KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG "${KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG_OVERRIDE}"
      "Resolved Vulkan-Headers tag Kompute uses.")
    message(STATUS "Kompute Vulkan-Headers tag overridden to ${KOMPUTE_OPT_BUILT_IN_VULKAN_HEADER_TAG}")
  endif()

  if(TARGET Vulkan::Headers)
    _myproject_force_cache_bool(KOMPUTE_OPT_USE_BUILT_IN_VULKAN_HEADER OFF
                                "Use Vulkan headers from parent project if already provided.")
    message(
      STATUS "Using existing Vulkan::Headers target from parent project; disabling Kompute built-in Vulkan-Headers.")
  endif()

  set(KOMPUTE_OPT_DISABLE_VULKAN_VERSION_CHECK ON)

  unset(_myproject_kompute_header_tag)
  unset(_myproject_kompute_vulkan_version)
endmacro()

# Must stay >= the absl_TAG FuzzTest pins in
# third_party/FUZZTEST/cmake/BuildDependencies.cmake — this declaration comes
# first and wins, and older LTS releases lack targets FuzzTest links against
# (e.g. absl::random_mocking_access).
# renovate: datasource=github-tags depName=abseil/abseil-cpp versioning=loose
set(ABSL_TAG 20260817.0)
# SYSTEM, so -Werror spares its headers' warnings; not under clang-cl, which then misparses its function_ref.h.
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  set(_myproject_absl_system "")
else()
  set(_myproject_absl_system SYSTEM)
endif()
FetchContent_Declare(
  abseil-cpp
  GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
  GIT_TAG ${ABSL_TAG}
  GIT_SHALLOW 1
  ${_myproject_absl_system})
unset(_myproject_absl_system)
set(ABSL_PROPAGATE_CXX_STD ON)
set(BUILD_TESTING_OLD "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
FetchContent_MakeAvailable(abseil-cpp)
set(BUILD_TESTING "${BUILD_TESTING_OLD}")

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
   AND MSVC
   AND myproject_ENABLE_SANITIZER_ADDRESS)
  # Abseil overrides the MSVC runtime selection in its own CMakeLists.
  # Force it back to /MD so its STL mode matches the rest of the Windows ASan build.
  _myproject_collect_external_targets(_external_targets)
  foreach(_external_target IN LISTS _external_targets)
    if(_external_target MATCHES "^absl_")
      _myproject_set_msvc_runtime_if_linkable("${_external_target}" "MultiThreadedDLL")
    endif()
  endforeach()
endif()

if(BUILD_TESTING)
  # include google test to project
  # A googletest bump moves the URL and its hash together; Renovate refuses to move a hashed archive alone.
  FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.zip
    URL_HASH SHA256=63b9c77751a5b8f492486005f67533fdc58682b67476fcb91650be5958d5195a
    SYSTEM)

  # For Windows: Prevent overriding the parent project's compiler/linker settings
  _myproject_force_cache_bool(gtest_force_shared_crt ON "")
  # Linked statically into the suites; its install rules put headers, .libs and CMake files in every Windows package.
  _myproject_force_cache_bool(INSTALL_GTEST OFF "")
  FetchContent_MakeAvailable(googletest)
endif()

_myproject_set_cache_bool(BENCHMARK_ENABLE_TESTING OFF "Disable benchmark testing as we don't need it.")
_myproject_set_cache_bool(BENCHMARK_INSTALL_DOCS OFF "Disable benchmark testing as we don't need it.")
_myproject_set_cache_bool(BENCHMARK_ENABLE_INSTALL OFF "Disable benchmark install to avoid overwriting vendor install.")
_myproject_set_cache_bool(BENCHMARK_USE_BUNDLED_GTEST OFF "Disable the bundled GTest usage.")

if(myproject_DISABLE_EXCEPTIONS)
  _myproject_force_cache_bool(BENCHMARK_ENABLE_EXCEPTIONS OFF
                              "Disable benchmark exceptions to match project configuration.")
else()
  _myproject_force_cache_bool(BENCHMARK_ENABLE_EXCEPTIONS ON
                              "Enable benchmark exceptions to match project configuration.")
endif()

# SYSTEM, like the suites' other foreign headers: the perf suite builds with the project's warnings.
add_subdirectory(GOOGLE_BENCHMARK SYSTEM)

kataglyphis_fuzztest_enabled(_myproject_fuzz)
if(_myproject_fuzz)
  kataglyphis_add_fuzztest("${CMAKE_CURRENT_SOURCE_DIR}/FUZZTEST")
endif()

FetchContent_Declare(
  GSL
  GIT_REPOSITORY "https://github.com/microsoft/GSL"
  # renovate: datasource=github-tags depName=microsoft/GSL
  GIT_TAG "v5.0.1")
FetchContent_MakeAvailable(GSL)

# set all glfw dependencies
_myproject_force_cache_bool(GLFW_BUILD_DOCS OFF "")
_myproject_force_cache_bool(GLFW_BUILD_TESTS OFF "")
_myproject_force_cache_bool(GLFW_BUILD_EXAMPLES OFF "")
# Linked statically; its headers, archive and CMake package would ship in every package (and clash with libglfw3-dev).
_myproject_force_cache_bool(GLFW_INSTALL OFF "")

# These wrappers keep third-party headers as SYSTEM includes so our analysis and
# warning settings stay focused on project code.
_myproject_add_system_interface_library(stb STB)
_myproject_add_system_interface_library(imgui IMGUI IMGUI/backends)
_myproject_add_system_interface_library(glm GLM)
_myproject_add_system_interface_library(vma VULKAN_MEMORY_ALLOCATOR/include)

# SYSTEM like spdlog's: the engine reads glfw3.h, and -Werror is for the engine's own code.
add_subdirectory(GLFW SYSTEM)

_myproject_force_cache_bool(SPDLOG_NO_EXCEPTIONS ON
                            "Disable SPDLOG exceptions (required when exceptions are disabled globally)")

# SYSTEM: their headers' 124 and 12 GCC warnings (job 135983570345) are not this project's (hub CON295 (c)).
add_subdirectory(SPDLOG SYSTEM)
# GCC's LTO link warns in its bundled fmt whatever SYSTEM says (8 -Wstringop-overflow, job 137728645504); LTO gains a logger nothing.
set_target_properties(spdlog PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_subdirectory(NLOHMANN_JSON SYSTEM)

# https://stackoverflow.com/questions/49591804/clang-tidy-cmake-exclude-file-from-check/49591908#49591908
# with this trick IMGUI will be excluded from time consuming static code analysis
# we do not want to analyze imgui ...
# and we will not to all this for our testing executable again :)
add_library(IMGUI OBJECT ${IMGUI_FILTER})

target_link_libraries(
  IMGUI
  PRIVATE ${CMAKE_DL_LIBS}
          Vulkan::Vulkan
          glfw
          imgui)

target_include_directories(IMGUI PRIVATE ${Vulkan_INCLUDE_DIRS})

set_target_properties(IMGUI PROPERTIES CXX_CLANG_TIDY "" CXX_CPPCHECK "")

if(WIN32)
  set(Rust_CARGO
      "${CMAKE_SOURCE_DIR}/third_party/ANTfrastructure/windows/scripts/cargo-retry.cmd"
      CACHE FILEPATH "Cargo wrapper used to retry transient Windows file-lock failures" FORCE)
endif()

# A commit, not v0.6.1: that tag lacks the CARGO_HOME and cxxbridge-cmd fixes; move to the first tag after it.
FetchContent_Declare(
  Corrosion
  GIT_REPOSITORY https://github.com/corrosion-rs/corrosion.git
  GIT_TAG c4786e7ae2d5ade784aca29448df362c874ed04e)
FetchContent_MakeAvailable(Corrosion)

option(KATAGLYPHIS_BUILD_KOMPUTE_PLAYGROUND
       "Build the Kompute playground and its kompute dependency (exceptions enabled; not part of the engine)" OFF)

if(WIN32)
  add_definitions(-D_CRT_SECURE_NO_WARNINGS)
endif()

# Kompute exists solely for Src/KomputePlayground; configuring and building it
# (plus its Vulkan-Headers resolution) in every engine build paid for a demo
# nobody ran by default.
if(KATAGLYPHIS_BUILD_KOMPUTE_PLAYGROUND)
  _myproject_configure_kompute_vulkan()
  add_subdirectory(KOMPUTE)
endif()
