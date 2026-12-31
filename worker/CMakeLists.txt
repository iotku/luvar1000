# Windows side of the component bridge. Build it with tools/build-worker.sh, or with
# worker/build.ps1 on Windows. The .vcxproj files are the reference: keep both in step.
cmake_minimum_required(VERSION 3.25)
project(worker LANGUAGES CXX)

if(NOT MSVC)
  message(FATAL_ERROR "Components use the MSVC C++ ABI, so this needs cl or clang-cl")
endif()
set(CMAKE_CXX_STANDARD 20) # as the SDK
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
option(USE_PCH "Use precompiled headers to speed up builds" ON)
option(USE_CCACHE "Use sccache or ccache when available" ON)
if(USE_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(_compiler_launcher NAMES sccache ccache)
  if(_compiler_launcher)
    message(STATUS "Compiler cache: ${_compiler_launcher}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${_compiler_launcher}")
  endif()
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(BITS 64)
else()
  set(BITS 32)
endif()

set(SDK "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

# The vendored SDK, with the options of its own project files.
function(sdk_options target)
  target_include_directories(${target} SYSTEM PUBLIC "${SDK}/foobar2000" "${SDK}")
  target_compile_definitions(${target} PRIVATE NDEBUG UNICODE _UNICODE)
  target_compile_options(${target} PRIVATE /GR- /GS- /Gy /fp:fast /W0)
endfunction()

file(GLOB PFC_SOURCES CONFIGURE_DEPENDS "${SDK}/pfc/*.cpp")
list(REMOVE_ITEM PFC_SOURCES
  "${SDK}/pfc/nix-objects.cpp"
  "${SDK}/pfc/synchro_nix.cpp"
  "${SDK}/pfc/stdafx.cpp"
  "${SDK}/pfc/selftest.cpp")
add_library(pfc STATIC ${PFC_SOURCES})
sdk_options(pfc)
if(USE_PCH)
  target_precompile_headers(pfc PRIVATE "${SDK}/pfc/pfc-lite.h")
endif()

file(GLOB SDK_SOURCES CONFIGURE_DEPENDS "${SDK}/foobar2000/SDK/*.cpp")
list(REMOVE_ITEM SDK_SOURCES "${SDK}/foobar2000/SDK/stdafx.cpp")
add_library(sdk STATIC ${SDK_SOURCES})
sdk_options(sdk)
if(USE_PCH)
  target_precompile_headers(sdk PRIVATE "${SDK}/foobar2000/SDK/foobar2000-sdk-pch.h")
endif()

add_library(component_client STATIC "${SDK}/foobar2000/foobar2000_component_client/component_client.cpp")
sdk_options(component_client)

# Components import helpers from a DLL with exactly this name.
file(GLOB SHARED_SOURCES CONFIGURE_DEPENDS "${SDK}/foobar2000/shared/*.cpp")
list(REMOVE_ITEM SHARED_SOURCES
  "${SDK}/foobar2000/shared/shared-nix.cpp"
  "${SDK}/foobar2000/shared/stdafx.cpp")
add_library(shared SHARED ${SHARED_SOURCES})
sdk_options(shared)
if(USE_PCH)
  target_precompile_headers(shared PRIVATE "${SDK}/foobar2000/shared/shared.h")
endif()
target_compile_definitions(shared PRIVATE _CRT_SECURE_NO_WARNINGS SHARED_EXPORTS _WINDLL)
target_link_libraries(shared PRIVATE pfc comctl32 imagehlp uxtheme dbghelp)

add_library(component_common INTERFACE)
target_compile_definitions(component_common INTERFACE NDEBUG NOMINMAX UNICODE _UNICODE)
target_compile_options(component_common INTERFACE /W3 /utf-8 /fp:precise)
target_link_libraries(component_common INTERFACE component_client sdk pfc shared)

# The player's title formatting
add_library(player_text STATIC ../src/core/titleformat.cpp ../src/core/track_fields.cpp ../src/core/statistics.cpp ../src/core/fields.cpp ../src/core/text.cpp)
target_compile_features(player_text PRIVATE cxx_std_20)
target_compile_definitions(player_text PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(player_text PRIVATE /W3 /utf-8)

add_executable(luvar-worker main.cpp worker.cpp platform_windows.cpp files_windows.cpp services_windows.cpp host_files.cpp host_player.cpp host_config.cpp host_playlists.cpp remote.cpp settings.cpp places.cpp mirror.cpp colours.cpp runtime.cpp viewer.cpp commands.cpp visual.cpp sound.cpp capture.cpp capture_vulkan.cpp film.cpp services.cpp screens.cpp formatting.cpp fonts.cpp shaders.cpp stall.cpp drag.cpp trees.cpp subclass.cpp ../src/tags/tags.cpp)
set_target_properties(luvar-worker PROPERTIES OUTPUT_NAME luvar-worker${BITS})
target_link_libraries(luvar-worker PRIVATE component_common player_text uxtheme advapi32 ole32 shell32)
target_link_options(luvar-worker PRIVATE /MANIFEST:EMBED) # names the newer controls, see main.cpp
if(USE_PCH)
  target_precompile_headers(luvar-worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pch.h")
  set_source_files_properties(../src/tags/tags.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

add_library(foo_dsp_fixture SHARED fixture/fixture.cpp fixture/visuals.cpp)
target_link_libraries(foo_dsp_fixture PRIVATE component_common d2d1 d3d11 d3dcompiler d3d9 ddraw opengl32)
