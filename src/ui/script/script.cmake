# Scripted panels, see docs/scripted-panels.md. The panels need QuickJS (Debian and Ubuntu: libquickjs). Without it the
# player builds all the same, and they say what is missing.
set(SCRIPT_SOURCES src/ui/script/value.cpp src/ui/script/engine.cpp src/ui/script/graphics.cpp src/ui/script/files.cpp src/ui/script/tracks.cpp
    src/ui/script/host.cpp src/ui/script/host_drawing.cpp src/ui/script/host_window.cpp src/ui/script/host_menus.cpp
    src/ui/script/host_player.cpp src/ui/script/host_playlists.cpp src/ui/script/host_utils.cpp src/ui/script/panel.cpp src/ui/script/quickjs_engine.cpp)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU") # it takes the unused kinds of a std::variant for forgotten ones when it moves one
  set_source_files_properties(${SCRIPT_SOURCES} tests/script_test.cpp PROPERTIES COMPILE_OPTIONS "-Wno-maybe-uninitialized")
endif()
qt_add_resources(ui script PREFIX /script BASE src/ui/script/js FILES src/ui/script/js/prelude.js src/ui/script/js/flags.js src/ui/script/js/helpers.js
                 src/ui/script/js/samples/now_playing.js src/ui/script/js/samples/seekbar.js src/ui/script/js/samples/buttons.js)
option(SCRIPTS "Run scripted panels with QuickJS, if it is installed" ON)
if(SCRIPTS)
  find_path(QUICKJS_INCLUDE quickjs.h PATH_SUFFIXES quickjs)
  find_library(QUICKJS_LIBRARY quickjs PATH_SUFFIXES quickjs)
  if(QUICKJS_INCLUDE AND QUICKJS_LIBRARY) # versions before 2025 cannot stop a regular expression that never ends, and have no number to ask for
    file(STRINGS ${QUICKJS_INCLUDE}/quickjs.h QUICKJS_NEW REGEX "JS_GetAnyOpaque")
  endif()
endif()
if(NOT QUICKJS_NEW)
  list(REMOVE_ITEM SCRIPT_SOURCES src/ui/script/quickjs_engine.cpp)
endif()
target_sources(ui PRIVATE ${SCRIPT_SOURCES})
if(QUICKJS_NEW)
  message(STATUS "Scripted panels: with QuickJS")
  set_source_files_properties(src/ui/script/quickjs_engine.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  target_include_directories(ui SYSTEM PRIVATE ${QUICKJS_INCLUDE})
  target_compile_definitions(ui PRIVATE HAVE_QUICKJS)
  target_link_libraries(ui PRIVATE ${QUICKJS_LIBRARY} m ${CMAKE_DL_LIBS} Threads::Threads)
elseif(SCRIPTS AND QUICKJS_INCLUDE AND QUICKJS_LIBRARY)
  message(STATUS "Scripted panels: without an engine, as QuickJS is older than 2025 and could not be stopped safely")
else()
  message(STATUS "Scripted panels: without an engine, as QuickJS was not found")
endif()
