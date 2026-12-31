# foobar2000 components compiled for Linux, from their own source with the SDK in worker/sdk.
# They are .so files that export foobar2000_get_interface, as a DLL does on Windows.
#
#   add_component(foo_example main.cpp decoder.cpp)
set(SDK "${PROJECT_SOURCE_DIR}/worker/sdk")

file(GLOB SDK_SOURCES CONFIGURE_DEPENDS "${SDK}/pfc/*.cpp" "${SDK}/foobar2000/SDK/*.cpp" "${SDK}/foobar2000/helpers/*.cpp")
# Precompiled headers, tests, and what is for Windows only
list(FILTER SDK_SOURCES EXCLUDE REGEX "/(stdafx|StdAfx|selftest|win32_op|AutoComplete|CTableEditHelper-Legacy|DarkMode|WindowPositionUtils|inplace_edit|image_load_save|ui_element_helpers)\\.cpp$")
add_library(component_sdk STATIC EXCLUDE_FROM_ALL ${SDK_SOURCES}
  "${SDK}/foobar2000/shared/shared-nix.cpp" "${SDK}/foobar2000/shared/audio_math.cpp" "${SDK}/foobar2000/shared/utf8.cpp"
  shared_linux.cpp)
target_include_directories(component_sdk SYSTEM PUBLIC "${SDK}/foobar2000" "${SDK}")
target_include_directories(component_sdk PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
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

function(add_component name)
  add_library(${name} MODULE ${ARGN})
  target_link_libraries(${name} PRIVATE component_entry component_sdk)
  # exports.map: templates of the standard library would be seen in spite of the options above, and shared among components
  target_link_options(${name} PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL "-Wl,--version-script=${PROJECT_SOURCE_DIR}/native/component/exports.map")
  set_target_properties(${name} PROPERTIES PREFIX "" LINK_DEPENDS "${PROJECT_SOURCE_DIR}/native/component/exports.map")
endfunction()

# Runs them, for the player: the parts of the worker that have nothing to do with Windows, and what is different here
set(WORKER "${PROJECT_SOURCE_DIR}/worker")
add_executable(luvar-host main_linux.cpp files_linux.cpp services_linux.cpp described.cpp advanced.cpp dialogs.cpp
  "${WORKER}/worker.cpp" "${WORKER}/commands.cpp" "${WORKER}/formatting.cpp" "${WORKER}/host_config.cpp" "${WORKER}/host_files.cpp"
  "${WORKER}/host_player.cpp" "${WORKER}/host_playlists.cpp" "${WORKER}/places.cpp" "${WORKER}/remote.cpp" "${WORKER}/services.cpp"
  "${WORKER}/sound.cpp" "${PROJECT_SOURCE_DIR}/src/tags/tags.cpp")
target_include_directories(luvar-host PRIVATE "${WORKER}")
target_link_libraries(luvar-host PRIVATE component_entry component_sdk core Threads::Threads ${CMAKE_DL_LIBS})

if(BUILD_TESTING)
  add_component(foo_dsp_fixture "${WORKER}/fixture/fixture.cpp")
endif()
