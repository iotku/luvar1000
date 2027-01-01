# foobar2000 components compiled for Linux, from their own source with the SDK in worker/sdk.
# They are .so files that export foobar2000_get_interface, as a DLL does on Windows. For projects outside of the player as well:
#
#   include(/path/to/luvar1000/native/component/component.cmake)
#   add_component(foo_example main.cpp decoder.cpp)
#   add_component_package(foo_example windows/foo_example.fb2k-component)   # optional: makes the file to install
#
# See docs/component-authors.md, and the folder example.
include_guard(GLOBAL)
cmake_minimum_required(VERSION 3.22)
set(COMPONENT_FOLDER "${CMAKE_CURRENT_LIST_DIR}")
cmake_path(GET COMPONENT_FOLDER PARENT_PATH SDK)
cmake_path(GET SDK PARENT_PATH SDK)
set(SDK "${SDK}/worker/sdk")
find_package(Threads REQUIRED)

file(GLOB SDK_SOURCES CONFIGURE_DEPENDS "${SDK}/pfc/*.cpp" "${SDK}/foobar2000/SDK/*.cpp" "${SDK}/foobar2000/helpers/*.cpp")
# Precompiled headers, tests, and what is for Windows only
list(FILTER SDK_SOURCES EXCLUDE REGEX "/(stdafx|StdAfx|selftest|win32_op|AutoComplete|CTableEditHelper-Legacy|DarkMode|WindowPositionUtils|inplace_edit|image_load_save|ui_element_helpers)\\.cpp$")
add_library(component_sdk STATIC EXCLUDE_FROM_ALL ${SDK_SOURCES}
  "${SDK}/foobar2000/shared/shared-nix.cpp" "${SDK}/foobar2000/shared/audio_math.cpp" "${SDK}/foobar2000/shared/utf8.cpp"
  "${COMPONENT_FOLDER}/shared_linux.cpp")
target_include_directories(component_sdk SYSTEM PUBLIC "${SDK}/foobar2000" "${SDK}")
target_include_directories(component_sdk PUBLIC "${COMPONENT_FOLDER}")
target_compile_features(component_sdk PUBLIC cxx_std_20)
target_compile_definitions(component_sdk PUBLIC NDEBUG)
# Several components share a process, and each has the SDK and its list of services in itself: nothing but the entry
# point may be seen from outside. The SDK reads memory as other types, which MSVC and Apple's clang bear with
target_compile_options(component_sdk PUBLIC -fvisibility=hidden -fvisibility-inlines-hidden -fno-strict-aliasing PRIVATE -w)
if(SANITIZE) # the SDK copies nothing from nowhere in many places, as memcpy(p, nullptr, 0)
  target_compile_options(component_sdk PUBLIC -fno-sanitize=nonnull-attribute)
endif()
set_target_properties(component_sdk PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(component_sdk PUBLIC Threads::Threads)

# Holds the entry point, which nothing refers to: so it goes into each component as an object
add_library(component_entry OBJECT EXCLUDE_FROM_ALL "${SDK}/foobar2000/foobar2000_component_client/component_client.cpp")
set_target_properties(component_entry PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(component_entry PUBLIC component_sdk)
target_compile_options(component_entry PRIVATE -w)

set(COMPONENT_FOLDER "${COMPONENT_FOLDER}" CACHE INTERNAL "")
function(add_component name)
  add_library(${name} MODULE ${ARGN})
  target_link_libraries(${name} PRIVATE component_entry component_sdk)
  # exports.map: templates of the standard library would be seen in spite of the options above, and shared among components
  target_link_options(${name} PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL "-Wl,--version-script=${COMPONENT_FOLDER}/exports.map")
  set_target_properties(${name} PROPERTIES PREFIX "" LINK_DEPENDS "${COMPONENT_FOLDER}/exports.map")
endfunction()

# Windows that a file describes instead of the source, see "Windows without code" in docs/component-authors.md. It goes wherever the
# component goes
function(add_component_description name file)
  cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  set_target_properties(${name} PROPERTIES COMPONENT_DESCRIPTION "${file}")
  add_custom_target(${name}-description ALL COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${file}" "$<TARGET_FILE_DIR:${name}>/${name}.qml" VERBATIM)
  add_dependencies(${name} ${name}-description)
endfunction()

# A component whose source is made for Windows, and stays as it is: what is compiled is a copy in the build folder, which
# tools/port-source.py makes. See "Porting a component of somebody else" in docs/component-authors.md.
#
#   port_component(foo_example
#     SOURCE /path/to/its/source         # only read. All of its .cpp files are compiled
#     WITHOUT_CLASSES example_page       # left out, with what registers them
#     WITHOUT_FILES "tests/*"            # left out
#     INCLUDE . engine                   # folders below SOURCE that the compiler searches. Without it: SOURCE itself
#     EXTRA linux.cpp                    # files of your own
#     PATCHES small.patch                # for what nothing else can do, made with git diff in SOURCE
#     DESCRIPTION page.qml               # see add_component_description
#     CODE_PAGE 932                      # of old files that it reads, unless 1252
#     OLDER_SETTINGS)                    # its cfg_var are those of older SDKs: it uses get_value() and the like
function(port_component name)
  cmake_parse_arguments(PARSE_ARGV 1 o "OLDER_SETTINGS" "SOURCE;DESCRIPTION;CODE_PAGE" "WITHOUT_CLASSES;WITHOUT_FILES;INCLUDE;EXTRA;PATCHES")
  if(o_UNPARSED_ARGUMENTS OR NOT o_SOURCE)
    message(FATAL_ERROR "port_component(${name}): SOURCE is needed, and this is not known: ${o_UNPARSED_ARGUMENTS}")
  endif()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  cmake_path(ABSOLUTE_PATH o_SOURCE BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
  cmake_path(GET COMPONENT_FOLDER PARENT_PATH tool)
  cmake_path(GET tool PARENT_PATH tool)
  string(APPEND tool "/tools/port-source.py")
  if(NOT o_INCLUDE)
    set(o_INCLUDE .)
  endif()
  set(copy "${CMAKE_CURRENT_BINARY_DIR}/${name}-source")
  set(command "${Python3_EXECUTABLE}" "${tool}" "${o_SOURCE}" "${copy}" --known "${COMPONENT_FOLDER}/windows" --known "${SDK}/foobar2000" --known "${SDK}")
  foreach(i IN LISTS o_INCLUDE)
    list(APPEND command --include "${i}")
  endforeach()
  foreach(c IN LISTS o_WITHOUT_CLASSES)
    list(APPEND command --without-class "${c}")
  endforeach()
  foreach(f IN LISTS o_WITHOUT_FILES)
    list(APPEND command --without-file "${f}")
  endforeach()
  foreach(p IN LISTS o_PATCHES)
    cmake_path(ABSOLUTE_PATH p BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    list(APPEND command --patch "${p}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${p}")
  endforeach()
  execute_process(COMMAND ${command} OUTPUT_VARIABLE sources ERROR_VARIABLE problem RESULT_VARIABLE result OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(result)
    message(FATAL_ERROR "${problem}")
  endif()
  file(GLOB_RECURSE original CONFIGURE_DEPENDS "${o_SOURCE}/*.c" "${o_SOURCE}/*.cc" "${o_SOURCE}/*.cpp" "${o_SOURCE}/*.cxx" "${o_SOURCE}/*.h" "${o_SOURCE}/*.hpp" "${o_SOURCE}/*.inl" "${o_SOURCE}/*.inc")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${original} "${tool}") # a change there makes another copy
  string(REPLACE "\n" ";" sources "${sources}")
  list(TRANSFORM sources PREPEND "${copy}/")
  add_component(${name} ${sources} ${o_EXTRA})
  foreach(i IN LISTS o_INCLUDE)
    target_include_directories(${name} PRIVATE "${copy}/${i}")
  endforeach()
  target_include_directories(${name} PRIVATE "${COMPONENT_FOLDER}/windows")
  target_compile_options(${name} PRIVATE -w) # those of MSVC were looked at, and nobody here changes them
  if(o_CODE_PAGE)
    target_compile_definitions(${name} PRIVATE LUVAR_CODE_PAGE=${o_CODE_PAGE})
  endif()
  if(o_OLDER_SETTINGS)
    target_compile_definitions(${name} PRIVATE LUVAR_CFG_VAR_LEGACY)
  endif()
  if(o_DESCRIPTION)
    add_component_description(${name} "${o_DESCRIPTION}")
  endif()
endfunction()

# The target NAME-package makes NAME.fb2k-component in the build folder. With that of the version for Windows, whose
# content is taken along, one file serves all systems
function(add_component_package name)
  string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" machine)
  if(machine STREQUAL "amd64")
    set(machine x86_64)
  elseif(machine STREQUAL "arm64")
    set(machine aarch64)
  endif()
  set(folder "${CMAKE_CURRENT_BINARY_DIR}/${name}-package")
  set(first)
  if(ARGC GREATER 1)
    cmake_path(ABSOLUTE_PATH ARGV1 BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set(first COMMAND "${CMAKE_COMMAND}" -E chdir "${folder}" "${CMAKE_COMMAND}" -E tar xf "${ARGV1}")
  endif()
  get_target_property(description ${name} COMPONENT_DESCRIPTION)
  set(described)
  if(description)
    set(described COMMAND "${CMAKE_COMMAND}" -E copy "${description}" "${folder}/linux-${machine}/${name}.qml")
  endif()
  add_custom_target(${name}-package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${folder}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}"
    ${first}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}/linux-${machine}"
    COMMAND "${CMAKE_COMMAND}" -E copy $<TARGET_FILE:${name}> "${folder}/linux-${machine}/"
    ${described}
    COMMAND "${CMAKE_COMMAND}" -E chdir "${folder}" "${CMAKE_COMMAND}" -E tar cf "${CMAKE_CURRENT_BINARY_DIR}/${name}.fb2k-component" --format=zip .
    DEPENDS ${name} VERBATIM)
endfunction()
