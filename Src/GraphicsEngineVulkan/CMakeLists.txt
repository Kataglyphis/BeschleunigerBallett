# update current positions
set(PROJECT_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/)
set(PROJECT_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/)

set(_KATAGLYPHIS_SOURCE_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared/
    ${CMAKE_CURRENT_SOURCE_DIR}/common/
    ${CMAKE_CURRENT_SOURCE_DIR}/renderer/
    ${CMAKE_CURRENT_SOURCE_DIR}/renderer/pushConstants/
    ${CMAKE_CURRENT_SOURCE_DIR}/scene/)

include(KataglyphisCMakeHelpers)
include(cmake/filters/SetProjectFilters.cmake)
include(cmake/SetSourceGroups.cmake)

file(GLOB_RECURSE VULKANRENDERER_SOURCES "*.cpp")

# Separate Main.cpp from library sources
set(VULKANRENDERER_MAIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Main.cpp")
list(REMOVE_ITEM VULKANRENDERER_SOURCES "${VULKANRENDERER_MAIN_SOURCE}")

# VMA's implementation has its own target: GCC 16 flags the SDK casts in it under a header unit.
set(VMA_IMPLEMENTATION_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/common/VmaImplementation.cpp")
list(REMOVE_ITEM VULKANRENDERER_SOURCES "${VMA_IMPLEMENTATION_SOURCE}")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15)
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/renderer/VulkanRenderer.cpp PROPERTIES COMPILE_OPTIONS
                                                                                                 "-fno-lto")
endif()

file(GLOB_RECURSE VULKANRENDERER_HEADERS "*.hpp")

kataglyphis_collect_module_interfaces(VULKAN_MODULE_INTERFACE_FILES "${CMAKE_CURRENT_SOURCE_DIR}")
kataglyphis_collect_module_interfaces(SHARED_MODULE_INTERFACE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/../shared")

# Generate config module file (shared between library and executable)
set(VULKAN_RENDERER_CONFIG_MODULE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(VULKAN_RENDERER_CONFIG_MODULE_FILE "${VULKAN_RENDERER_CONFIG_MODULE_DIR}/VulkanRendererConfig.ixx")
file(MAKE_DIRECTORY "${VULKAN_RENDERER_CONFIG_MODULE_DIR}")
configure_file(VulkanRendererConfig.ixx.in "${VULKAN_RENDERER_CONFIG_MODULE_FILE}" @ONLY)
set_source_files_properties("${VULKAN_RENDERER_CONFIG_MODULE_FILE}" PROPERTIES GENERATED TRUE)
list(APPEND VULKAN_MODULE_INTERFACE_FILES "${VULKAN_RENDERER_CONFIG_MODULE_FILE}")

# VulkanEngineCore: STATIC, which propagates C++20 modules better than OBJECT
add_library(VulkanEngineCore STATIC)

kataglyphis_set_module_scan(VulkanEngineCore)

# No module scan: a module-scanned target would route this TU through the header-unit launcher.
add_library(VmaImplementation STATIC "${VMA_IMPLEMENTATION_SOURCE}")
set_target_properties(VmaImplementation PROPERTIES CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15)
  set_source_files_properties(${VMA_IMPLEMENTATION_SOURCE} PROPERTIES COMPILE_OPTIONS "-fno-lto")
endif()
# System include, as the engine target has the SDK: clang's nullability notes in its headers are not ours to fix.
target_include_directories(VmaImplementation SYSTEM PRIVATE ${Vulkan_INCLUDE_DIRS})
# The VMA headers the engine's units see, in their order: the SDK's first, then the pinned submodule's.
target_link_libraries(VmaImplementation PRIVATE vma)
# A Debug build's gap behind every buffer: GPU-AV then reports a read one element past the end, even of an ObjMaterial.
target_compile_definitions(VmaImplementation PRIVATE $<$<CONFIG:Debug>:VMA_DEBUG_MARGIN=256>)
target_link_libraries(VulkanEngineCore PRIVATE VmaImplementation)

# PUBLIC: every translation unit doing projection math needs Vulkan's clip conventions.
target_compile_definitions(VulkanEngineCore PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)

kataglyphis_apply_runtime_compile_definitions(
  VulkanEngineCore
  RESOURCE_PATH_NON_MSVC
  "/../Resources/"
  RESOURCE_PATH_MSVC
  "/../../Resources/"
  INCLUDE_PATH_NON_MSVC
  "/../Src/GraphicsEngineVulkan/"
  INCLUDE_PATH_MSVC
  "/../../Src/GraphicsEngineVulkan/"
  IMGUI_FONTS_PATH_NON_MSVC
  "/../third_party/IMGUI/misc/fonts/"
  IMGUI_FONTS_PATH_MSVC
  "/../../third_party/IMGUI/misc/fonts/")

target_sources(
  VulkanEngineCore
  PRIVATE ${VULKANRENDERER_SOURCES}
  PUBLIC FILE_SET
         HEADERS
         BASE_DIRS
         ${PROJECT_INCLUDE_DIR}
         FILES
         ${VULKANRENDERER_HEADERS})

target_sources(
  VulkanEngineCore
  PUBLIC FILE_SET
         CXX_MODULES
         TYPE
         CXX_MODULES
         BASE_DIRS
         ${CMAKE_CURRENT_SOURCE_DIR}/..
         ${VULKAN_RENDERER_CONFIG_MODULE_DIR}
         FILES
         ${VULKAN_MODULE_INTERFACE_FILES}
         ${SHARED_MODULE_INTERFACE_FILES})

target_include_directories(VulkanEngineCore PUBLIC ${Vulkan_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_compile_definitions(VulkanEngineCore PUBLIC VULKAN_HPP_NO_EXCEPTIONS VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1)

target_link_libraries(
  VulkanEngineCore
  PUBLIC ${CMAKE_DL_LIBS}
         Threads::Threads
         Vulkan::Vulkan
         glfw
         imgui
         stb
         glm
         vma
         # enable compiler warnings
         myproject_warnings
         # enable sanitizers
         myproject_options
         # spdlog/nlohmann_json/GSL need to be PUBLIC because Main.cpp and test files use them
         GSL
         spdlog::spdlog
         nlohmann_json::nlohmann_json)

# DisplayHdr.cpp asks DXGI whether the window's display is in HDR mode.
if(WIN32)
  target_link_libraries(VulkanEngineCore PRIVATE dxgi)
endif()

# The bridge's generated headers must exist before module scanning.
add_dependencies(VulkanEngineCore oxidant_bridge)
target_link_libraries(VulkanEngineCore PUBLIC kataglyphis_cxx_bridge oxidant_bridge)

# Linux Debug ASan, except under TSan (mutually exclusive) and cross builds (no target ASan runtime).
set(_kat_dbg_linux "$<AND:$<CONFIG:Debug>,$<PLATFORM_ID:Linux>>")
set(_kat_dbg_linux_asan
    "$<AND:$<CONFIG:Debug>,$<PLATFORM_ID:Linux>,$<NOT:$<BOOL:${myproject_ENABLE_SANITIZER_THREAD}>>,$<NOT:$<BOOL:${CMAKE_CROSSCOMPILING}>>>"
)
target_compile_options(VulkanEngineCore PUBLIC $<${_kat_dbg_linux_asan}:-fsanitize=address>
                                               $<${_kat_dbg_linux}:-fno-omit-frame-pointer>)
target_link_options(VulkanEngineCore PUBLIC $<${_kat_dbg_linux_asan}:-fsanitize=address>)

# The BeschleunigerBallett executable
add_executable(${PROJECT_NAME})
include(CPackCommon)
kataglyphis_add_windows_icon(${PROJECT_NAME} "${PROJECT_SOURCE_DIR}/images/faviconNew.ico")

kataglyphis_set_module_scan(${PROJECT_NAME})

target_sources(
  ${PROJECT_NAME}
  PRIVATE ${VULKANRENDERER_MAIN_SOURCE}
          # IMGUI object library - excluded from static analysis
          $<TARGET_OBJECTS:IMGUI>)

# A shipped Windows program opens no console beside its window; /ENTRY keeps main() its start, not WinMain.
if(WIN32)
  set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release>)
  target_link_options(${PROJECT_NAME} PRIVATE $<$<CONFIG:Release>:/ENTRY:mainCRTStartup>)
endif()

# Since CMake 3.28 the PUBLIC CXX_MODULES file set makes the modules importable here.
target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngineCore absl::flags_parse)

# A warning in the product is an error (-Werror, /WX under clang-cl), as in the suites and fuzz targets.
set_target_properties(VulkanEngineCore ${PROJECT_NAME} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
