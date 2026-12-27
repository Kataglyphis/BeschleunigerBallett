# The list of the runtime libraries that a Linux package brings for older hosts; see docs/source/LICENSES-README.md.
get_filename_component(_myproject_notices_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Call it after the closure: it lists what each generator is about to pack. Further arguments go to the hub's reader.
function(myproject_install_runtime_notices)
  if(NOT
     CMAKE_SYSTEM_NAME
     STREQUAL
     "Linux")
    return()
  endif()
  find_package(
    Python3
    COMPONENTS Interpreter
    REQUIRED)
  # The compiler's C++ runtime comes first, as in the closure; the distribution's package would name another version.
  set(_search "/usr/lib/${CMAKE_SYSTEM_PROCESSOR}-linux-gnu")
  if(CMAKE_CXX_COMPILER)
    execute_process(
      COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libstdc++.so.6
      OUTPUT_VARIABLE _libstdcxx
      OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    if(IS_ABSOLUTE "${_libstdcxx}")
      get_filename_component(_compiler_runtime_dir "${_libstdcxx}" DIRECTORY)
      list(PREPEND _search "${_compiler_runtime_dir}")
    endif()
  endif()
  set(_args "")
  foreach(_dir IN LISTS _search)
    string(APPEND _args " --search \"${_dir}\"")
  endforeach()
  foreach(_arg IN LISTS ARGN)
    string(APPEND _args " \"${_arg}\"")
  endforeach()
  set(_hub "${_myproject_notices_root}/third_party/ANTfrastructure/linux/scripts")
  set(_licenses "share/licenses/${PROJECT_NAME}")
  install(
    CODE "set(_notices_root \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
execute_process(COMMAND \"${Python3_EXECUTABLE}\" -I \"${_hub}/06-packaging/third_party_notices_tree.py\"
  --manifest \"${_myproject_notices_root}/licenses/linux-runtime.json\" --root \"\${_notices_root}\"
  --dest \"\${_notices_root}/${_licenses}/runtime\" --platform linux --repo \"${_myproject_notices_root}\"
  --project \"${PROJECT_NAME}\" --project-license \"${_licenses}/LICENSE\"
  --versions-env \"${_hub}/01-core/versions.env\" --dpkg dpkg${_args} COMMAND_ERROR_IS_FATAL ANY)
")
endfunction()
