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
  add_custom_target(${name}-package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${folder}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}"
    ${first}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}/linux-${machine}"
    COMMAND "${CMAKE_COMMAND}" -E copy $<TARGET_FILE:${name}> "${folder}/linux-${machine}/"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${folder}" "${CMAKE_COMMAND}" -E tar cf "${CMAKE_CURRENT_BINARY_DIR}/${name}.fb2k-component" --format=zip .
    DEPENDS ${name} VERBATIM)
endfunction()
