# vulkan.hpp as one Clang header unit: as text in every module it ran the renderer's importers out of source locations.
if(NOT
   CMAKE_CXX_COMPILER_ID
   STREQUAL
   "Clang"
   OR NOT MYPROJECT_CXX_SCAN_FOR_MODULES)
  return()
endif()

# This directory's compile rule: the compiler driver makes a header unit only of an input it takes for a header.
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  set(CMAKE_CXX_COMPILE_OBJECT
      "<CMAKE_CXX_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -w -clang:-fmodule-header=system -clang:-xc++-system-header -clang:-o<OBJECT> -c -- <SOURCE>"
  )
else()
  set(CMAKE_CXX_COMPILE_OBJECT
      "<CMAKE_CXX_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -w -fmodule-header=system -xc++-system-header -o <OBJECT> -c <SOURCE>"
  )
endif()

set(_header "${Vulkan_INCLUDE_DIR}/vulkan/vulkan.hpp")
set_source_files_properties("${_header}" PROPERTIES LANGUAGE CXX)
add_library(VulkanHeaderUnit OBJECT "${_header}")
# No launcher: sccache does not know this compile.
set_target_properties(VulkanHeaderUnit PROPERTIES CXX_SCAN_FOR_MODULES OFF CXX_COMPILER_LAUNCHER "")

# A unit and what imports it need the same flags, so it takes the engine's, but for the option that names the unit.
set(_flags "$<TARGET_PROPERTY:VulkanEngineCore,COMPILE_OPTIONS>")
target_compile_options(VulkanHeaderUnit PRIVATE "$<FILTER:${_flags},EXCLUDE,^-fmodule-file=>")
target_compile_definitions(VulkanHeaderUnit PRIVATE "$<TARGET_PROPERTY:VulkanEngineCore,COMPILE_DEFINITIONS>")
target_include_directories(VulkanHeaderUnit SYSTEM PRIVATE ${Vulkan_INCLUDE_DIRS})

target_compile_options(
  VulkanEngineCore PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:-fmodule-file=$<TARGET_OBJECTS:VulkanHeaderUnit>>"
                          "$<$<COMPILE_LANGUAGE:CXX>:-Wno-experimental-header-units>")
# A custom target, because an object library alone would not finish before the engine's first compile.
add_custom_target(vulkan_header_unit_built DEPENDS "$<TARGET_OBJECTS:VulkanHeaderUnit>")
add_dependencies(VulkanEngineCore vulkan_header_unit_built)
