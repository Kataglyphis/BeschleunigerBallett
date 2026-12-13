cmake_minimum_required(VERSION 3.28.0)

# set the project name
file(READ "VERSION.txt" PROJECT_VERSION_STR)
string(STRIP "${PROJECT_VERSION_STR}" PROJECT_VERSION_STR)

project(
  BeschleunigerBallett
  VERSION ${PROJECT_VERSION_STR}
  DESCRIPTION "Epic GPU accelerated rendering, compute engine using Vulkan and C++,C,Rust"
  HOMEPAGE_URL "https://jonasheinle.de/"
  LANGUAGES NONE)

# Make version available to C++ code globally
add_compile_definitions(PROJECT_VERSION="${PROJECT_VERSION_STR}")
# windows.h's min and max macros break std::min in FuzzTest (9a8a0332) under clang-cl, so every target defines NOMINMAX.
if(WIN32)
  add_compile_definitions(NOMINMAX)
endif()

set(AUTHOR "Jonas Heinle")

set(WINDOWS_CI
    OFF
    CACHE BOOL "Enable Windows CI build options")
set(MYPROJECT_CMAKE_DEBUG_LOG
    OFF
    CACHE BOOL "Enable additional verbose CMake configure logging")

# No --gcc-toolchain: the image's <triple>-clang++.cfg already selects its GCC for a bare clang.
enable_language(CXX C)

# Local cmake/ comes first, so a same-named module there overrides ANTfrastructure's.
set(KATAGLYPHIS_ANTFRASTRUCTURE_CMAKE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ANTfrastructure/cmake")
if(NOT EXISTS "${KATAGLYPHIS_ANTFRASTRUCTURE_CMAKE_DIR}/Sanitizers.cmake")
  message(
    FATAL_ERROR
      "ANTfrastructure submodule not checked out: ${KATAGLYPHIS_ANTFRASTRUCTURE_CMAKE_DIR} has no CMake modules. "
      "Run: git submodule update --init --recursive")
endif()
list(
  APPEND
  CMAKE_MODULE_PATH
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake"
  "${KATAGLYPHIS_ANTFRASTRUCTURE_CMAKE_DIR}")

include(PreventInSourceBuilds)

# The scenes are AssetANT release assets now (Resources/assets.lock), so a configure fetches what the build reads.
option(KATAGLYPHIS_FETCH_ASSETS "Fetch the locked scenes into Resources/Models (cmake/FetchAssets.cmake)" ON)
option(KATAGLYPHIS_FETCH_ALL_ASSETS "Fetch every locked scene, not only the ones the code, tests and packages read" OFF)
if(KATAGLYPHIS_FETCH_ASSETS)
  include(FetchAssets)
  kataglyphis_fetch_assets()
endif()

include(ProjectOptions)
include(MsvcRuntime)

myproject_setup_options()

myproject_global_options()

myproject_local_options()

if(myproject_ENABLE_COVERAGE
   AND NOT
       CMAKE_BUILD_TYPE
       STREQUAL
       "Release"
   AND CMAKE_CXX_COMPILER_ID MATCHES ".*Clang"
   AND NOT
       CMAKE_CXX_SIMULATE_ID
       STREQUAL
       "MSVC")
  add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
  add_link_options(-fprofile-instr-generate -fcoverage-mapping)
endif()

include(SystemLibDependencies)

# The launcher must be set before the first target, so this stays above add_subdirectory.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  include(GccHeaderUnits)
  # nlohmann's SSE serializer faulted on x86 inside its GCC header unit; the portable path does not.
  add_compile_definitions(JSON_NO_SIMD)
  set(MYPROJECT_NLOHMANN_JSON_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/third_party/NLOHMANN_JSON/include/nlohmann/json.hpp")
  set(MYPROJECT_PHYSICAL_DEVICE_CHOICES_HEADER
      "${CMAKE_CURRENT_SOURCE_DIR}/Src/GraphicsEngineVulkan/vulkan_base/PhysicalDeviceChoices.hpp")
  configure_file(cmake/header-units.json.in "${CMAKE_BINARY_DIR}/header-units.json" @ONLY)
  kataglyphis_enable_gcc_header_units(
    HEADER_MAP
    "${CMAKE_BINARY_DIR}/header-units.json"
    DROP_DEFINE_PREFIXES
    RELATIVE_IMGUI_FONTS_PATH
    RELATIVE_INCLUDE_PATH
    RELATIVE_RESOURCE_PATH
    BENCHMARK_STATIC_DEFINE
    DROP_FLAG_PREFIXES
    -flto
    -fno-lto
    DROP_INCLUDE_PREFIXES
    "${CMAKE_BINARY_DIR}/_deps/googletest-src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/GOOGLE_BENCHMARK/include"
    CANONICAL_FLAGS
    -fPIE=-fPIC
    -fpie=-fPIC)
endif()
include(Src/GraphicsEngineVulkan/cmake/filters/SetExternalLibsFilters.cmake)
add_subdirectory(third_party)

# Here, not first in Src/: CPackCommon's include_guard(GLOBAL) would keep its script paths in that directory's scope.
include(CPackCommon)
add_subdirectory(Src)

# The arm64 cross lane builds Release only, and its windows-11-arm job is the only place an arm64 test can run.
option(KATAGLYPHIS_RELEASE_COMMIT_TESTS "Also build the commit suite in Release (the arm64 cross lane)" OFF)
option(KATAGLYPHIS_RELEASE_FUZZ_TESTS "With it, the fuzz targets too, in FuzzTest unit mode without ASan (Windows)" OFF)

if(BUILD_TESTING)
  include(CTest)
  enable_testing()
  message(STATUS "BUILD_TESTING is ON - enabling CTest.")
  message(STATUS "Tests are enabled.!")
  # Here, not in Src/KomputePlayground: Src is added before testing is enabled, so a test there never reaches ctest.
  if(KATAGLYPHIS_BUILD_KOMPUTE_PLAYGROUND)
    add_test(NAME KomputePlayground.ArrayMultiply COMMAND kompute_array_mult)
  endif()
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    foreach(_myproject_debug_test_dir IN ITEMS Test/commit Test/compile Test/fuzz)
      add_subdirectory(${_myproject_debug_test_dir})
    endforeach()
    message(STATUS "Building test suites: commit, compile, fuzz (Debug)")
  elseif(CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    add_subdirectory(Test/perf)
    message(STATUS "Building test suite: perf (RelWithDebInfo)")
  elseif(CMAKE_BUILD_TYPE STREQUAL "Release" AND KATAGLYPHIS_RELEASE_COMMIT_TESTS)
    add_subdirectory(Test/commit)
    message(STATUS "Building test suite: commit (Release, KATAGLYPHIS_RELEASE_COMMIT_TESTS)")
    if(KATAGLYPHIS_RELEASE_FUZZ_TESTS)
      add_subdirectory(Test/fuzz)
    endif()
  else()
    message(
      STATUS
        "Skipping test suites for CMAKE_BUILD_TYPE='${CMAKE_BUILD_TYPE}'. Use Debug for commit/compile/fuzz or RelWithDebInfo for perf."
    )
  endif()
else()
  message(STATUS "BUILD_TESTING is OFF - skipping CTest enablement.")
  message(STATUS "Tests are disabled.!")
endif()

# for correct library output needed
install(
  TARGETS ${PROJECT_NAME}
  CONFIGURATIONS Release
  RUNTIME DESTINATION bin)

set(_myproject_runtime_resource_dirs
    images
    Resources/ShadersSlang/build
    Resources/Textures
    Resources/Models/crytek-sponza)

# The fetch stamp is checkout state, not a resource.
foreach(_myproject_resource_dir IN LISTS _myproject_runtime_resource_dirs)
  install(
    DIRECTORY ${_myproject_resource_dir}/
    DESTINATION ${_myproject_resource_dir}/
    PATTERN ".assetant-sha256" EXCLUDE)
endforeach()

# Every target gets the project's runtime, dependencies included: lld-link refuses a mix (hub MsvcRuntime).
kataglyphis_force_msvc_runtime("${CMAKE_CURRENT_SOURCE_DIR}")
kataglyphis_check_msvc_runtime("${CMAKE_CURRENT_SOURCE_DIR}")

include(cmake/SponzaLicenses.cmake)
include(cmake/ThirdPartyLicenses.cmake)
include(cmake/CargoLicenses.cmake)

set(_myproject_imgui_fonts
    third_party/IMGUI/misc/fonts/Cousine-Regular.ttf
    third_party/IMGUI/misc/fonts/DroidSans.ttf
    third_party/IMGUI/misc/fonts/Karla-Regular.ttf
    third_party/IMGUI/misc/fonts/ProggyClean.ttf
    third_party/IMGUI/misc/fonts/ProggyTiny.ttf
    third_party/IMGUI/misc/fonts/Roboto-Medium.ttf)

install(FILES ${_myproject_imgui_fonts} DESTINATION third_party/IMGUI/misc/fonts/)
if(UNIX AND NOT APPLE)
  # share/, not usr/share/: the .deb's /usr prefix completes it, and CPack's AppImage finds the entry by name.
  install(FILES docs/packaging/BeschleunigerBallett.desktop DESTINATION share/applications)
  install(
    FILES docs/packaging/BeschleunigerBallett.appdata.xml
    DESTINATION share/metainfo
    RENAME de.jonasheinle.BeschleunigerBallett.appdata.xml)
  install(
    FILES images/Engine_logo.png
    DESTINATION share/icons/hicolor/256x256/apps
    RENAME BeschleunigerBallett.png)
  install(
    FILES images/Engine_logo.png
    DESTINATION share/icons/hicolor/256x256/apps
    RENAME BeschleunigerBallett)
  install(
    FILES images/Engine_logo.png
    DESTINATION .
    RENAME BeschleunigerBallett.png)
endif()

include(cmake/CPackOptions.cmake)
