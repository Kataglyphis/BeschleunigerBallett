# vulkan.hpp as one Clang header module: as text in every module it ran the renderer's importers out of source locations.
if(NOT
   CMAKE_CXX_COMPILER_ID
   STREQUAL
   "Clang"
   OR NOT MYPROJECT_CXX_SCAN_FOR_MODULES)
  return()
endif()

# A header unit would do on Linux only: Clang loads one before the first line, and then skips the `#pragma once` headers in it.
set(_map "${CMAKE_CURRENT_BINARY_DIR}/vulkan_hpp.modulemap")
file(
  CONFIGURE
  OUTPUT
  "${_map}"
  CONTENT
  "module vulkan_hpp [system] {
  header \"@Vulkan_INCLUDE_DIR@/vulkan/vulkan.hpp\"
  export *
}
"
  @ONLY)

if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  set(_pass "-clang:")
  set(_as_cxx "-TP")
  set(_file_deps "-clang:-fmodule-file-deps")
else()
  set(_pass "")
  set(_as_cxx "-xc++")
  # Unused, so an error, where sccache preprocesses without a dependency file.
  set(_file_deps "SHELL:--start-no-unused-arguments -fmodule-file-deps --end-no-unused-arguments")
endif()

# This directory's compile rule: a module map in, a module file out.
set(CMAKE_CXX_COMPILE_OBJECT
    "<CMAKE_CXX_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -w ${_pass}-fmodule-name=vulkan_hpp -Xclang -emit-module ${_as_cxx} ${_pass}-o<OBJECT> -c -- <SOURCE>"
)
set_source_files_properties("${_map}" PROPERTIES LANGUAGE CXX OBJECT_DEPENDS "${Vulkan_INCLUDE_DIR}/vulkan/vulkan.hpp")
add_library(VulkanHeaderModule OBJECT "${_map}")
# No launcher: sccache does not know this compile.
set_target_properties(VulkanHeaderModule PROPERTIES CXX_SCAN_FOR_MODULES OFF CXX_COMPILER_LAUNCHER "")

# The module and what imports it need the same flags, so it takes the engine's, but for the options about its file.
set(_flags "$<TARGET_PROPERTY:VulkanEngineCore,COMPILE_OPTIONS>")
target_compile_options(VulkanHeaderModule PRIVATE "$<FILTER:${_flags},EXCLUDE,-fmodule-file>")
target_compile_definitions(VulkanHeaderModule PRIVATE "$<TARGET_PROPERTY:VulkanEngineCore,COMPILE_DEFINITIONS>")
target_include_directories(VulkanHeaderModule SYSTEM PRIVATE ${Vulkan_INCLUDE_DIRS})

# The dependency file names the module file: it would not name vulkan.hpp, and an SDK changed in place would go unnoticed.
target_compile_options(
  VulkanEngineCore
  PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:${_pass}-fno-implicit-modules>"
         "$<$<COMPILE_LANGUAGE:CXX>:${_pass}-fno-implicit-module-maps>"
         "$<$<COMPILE_LANGUAGE:CXX>:${_pass}-fmodule-map-file=${_map}>"
         "$<$<COMPILE_LANGUAGE:CXX>:${_pass}-fmodule-file=vulkan_hpp=$<TARGET_OBJECTS:VulkanHeaderModule>>"
         "$<$<COMPILE_LANGUAGE:CXX>:${_file_deps}>")
# A custom target, because an object library alone would not finish before the engine's first compile.
add_custom_target(vulkan_header_module_built DEPENDS "$<TARGET_OBJECTS:VulkanHeaderModule>")
add_dependencies(VulkanEngineCore vulkan_header_module_built)
