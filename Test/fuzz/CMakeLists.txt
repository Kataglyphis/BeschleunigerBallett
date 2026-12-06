include(${CMAKE_SOURCE_DIR}/Test/cmake/CommonTestBuild.cmake)

# Build trees persist between container builds, so without CONFIGURE_DEPENDS a new fuzz file never compiles.
file(
  GLOB
  _kataglyphis_fuzz_sources
  CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
# No VulkanEngineCore, so no Vulkan loader to start; SceneConfig.cpp logs a skipped model through spdlog.
kataglyphis_add_fuzz_suite(
  fuzzTestSuite
  SOURCES
  ${_kataglyphis_fuzz_sources}
  ${CMAKE_SOURCE_DIR}/Src/GraphicsEngineVulkan/scene/SceneConfig.cpp
  LINK
  myproject_options
  myproject_warnings
  glm
  stb
  spdlog::spdlog
  WORKING_DIRECTORY
  ${CMAKE_SOURCE_DIR})
kataglyphis_configure_common_test_target(fuzzTestSuite)
target_sources(
  fuzzTestSuite
  PUBLIC FILE_SET
         fuzzed_modules
         TYPE
         CXX_MODULES
         BASE_DIRS
         ${CMAKE_SOURCE_DIR}/Src/GraphicsEngineVulkan
         ${CMAKE_SOURCE_DIR}/Src/shared
         FILES
         ${CMAKE_SOURCE_DIR}/Src/GraphicsEngineVulkan/scene/SceneConfig.ixx
         ${CMAKE_SOURCE_DIR}/Src/GraphicsEngineVulkan/scene/ModelFileKind.ixx
         ${CMAKE_SOURCE_DIR}/Src/GraphicsEngineVulkan/scene/TextureDecode.ixx
         ${CMAKE_SOURCE_DIR}/Src/shared/util/ResourcePaths.ixx
         ${CMAKE_SOURCE_DIR}/Src/shared/util/Utf8Path.ixx
         ${CMAKE_SOURCE_DIR}/Src/shared/util/FileReader.ixx)
# SceneConfig.cpp names the engine's common/ headers from its root.
target_include_directories(fuzzTestSuite PRIVATE ${CMAKE_SOURCE_DIR}/Src/GraphicsEngineVulkan)
# Same values kataglyphis_apply_runtime_compile_definitions gives the engine, so paths and clip conventions match.
target_compile_definitions(fuzzTestSuite PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS
                                                 RELATIVE_RESOURCE_PATH="/../Resources/")
