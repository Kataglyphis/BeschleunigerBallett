# ANTfrastructure's GTestDiscovery (on CMAKE_MODULE_PATH) registers the tests and includes GoogleTest itself.
include(GTestDiscovery)
include(CrashDump)

# Like the product: VulkanEngineCore hands the suites the project's warnings, and a warning is an error.
function(kataglyphis_configure_common_test_sources test_target)
  set_target_properties(${test_target} PROPERTIES CXX_SCAN_FOR_MODULES ${MYPROJECT_CXX_SCAN_FOR_MODULES}
                                                  COMPILE_WARNING_AS_ERROR ON)
  target_include_directories(${test_target} PRIVATE ${CMAKE_SOURCE_DIR}/Test/shared)
endfunction()

function(kataglyphis_configure_common_test_target test_target)
  kataglyphis_configure_common_test_sources(${test_target})
  kataglyphis_add_crash_dump(${test_target})
endfunction()

function(kataglyphis_add_imgui_test_sources test_target)
  target_sources(${test_target} PRIVATE # IMGUI object library - excluded from static analysis
                                        $<TARGET_OBJECTS:IMGUI>)
endfunction()

function(kataglyphis_enable_windows_vulkan_delay_load test_target)
  if(WIN32 AND MSVC)
    target_link_options(${test_target} PRIVATE /DELAYLOAD:vulkan-1.dll)
    target_link_libraries(${test_target} PRIVATE delayimp)
  endif()
endfunction()

# WORKING_DIRECTORY is opt-in upstream; the suites read resources relative to the repo root, like the executable.
function(kataglyphis_configure_gtest_discovery test_target)
  kataglyphis_register_gtest_target(${test_target} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endfunction()
