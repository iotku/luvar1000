cmake_minimum_required(VERSION 3.25)

# The only place the product name is defined.
set(APP_NAME "luvar1000" CACHE STRING "Product name shown to users")
set(APP_DEVELOPER "io.github.iotku")
set(APP_ID "${APP_DEVELOPER}.${APP_NAME}") # names the menu entry, icon and Flatpak

project(player VERSION 0.2.1 LANGUAGES CXX)
get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT multi AND NOT CMAKE_BUILD_TYPE) # otherwise nothing would be optimised
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
option(SANITIZE_THREAD "Build with the thread sanitizer" OFF)
option(USE_PCH "Use precompiled headers to speed up builds" ON)
option(USE_CCACHE "Use sccache or ccache when available" ON)
option(USE_FAST_LINKER "Use mold or lld when available" ON)
option(BUILD_TOOLS "Build CLI tools" ON)
option(BUILD_TESTING "Build unit tests" ON)
option(BUILD_WINE_TEST "Build the Wine integration test" ON)
if(USE_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(_compiler_launcher NAMES sccache ccache)
  if(_compiler_launcher)
    message(STATUS "Compiler cache: ${_compiler_launcher}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${_compiler_launcher}")
  endif()
endif()
add_compile_options(-Wall -Wextra -Wconversion -Wno-sign-conversion)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
elseif(SANITIZE_THREAD)
  add_compile_options(-fsanitize=thread)
  add_link_options(-fsanitize=thread)
endif()
if(USE_FAST_LINKER AND NOT APPLE AND NOT MSVC)
  include(CheckLinkerFlag)
  check_linker_flag(CXX "-fuse-ld=mold" HAVE_FUSE_LD_MOLD)
  if(HAVE_FUSE_LD_MOLD)
    message(STATUS "Linker: mold")
    add_link_options(-fuse-ld=mold)
  else()
    check_linker_flag(CXX "-fuse-ld=lld" HAVE_FUSE_LD_LLD)
    if(HAVE_FUSE_LD_LLD)
      message(STATUS "Linker: lld")
      add_link_options(-fuse-ld=lld)
    endif()
  endif()
endif()
find_package(Threads REQUIRED)

add_library(bridge STATIC src/bridge/worker_client.cpp src/bridge/chain_host.cpp src/bridge/loaded_files.cpp)
target_include_directories(bridge PUBLIC src)
target_compile_definitions(bridge PUBLIC APP_NAME="${APP_NAME}")
target_link_libraries(bridge PUBLIC Threads::Threads)

# Titles, searches and what the player knows about tracks. Needs only the standard library.
add_library(core STATIC src/core/text.cpp src/core/fields.cpp src/core/track_fields.cpp src/core/titleformat.cpp src/core/query.cpp
                        src/core/playlists.cpp src/core/playlist_files.cpp src/core/fpl.cpp src/core/moved_files.cpp
                        src/core/file_names.cpp src/core/statistics.cpp)
target_include_directories(core PUBLIC src)
target_compile_definitions(core PRIVATE APP_NAME="${APP_NAME}" APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(core PRIVATE Threads::Threads)
if(USE_PCH)
  target_precompile_headers(core PRIVATE
    <algorithm> <array> <chrono> <cmath> <cstdint> <cstring> <functional> <map>
    <memory> <optional> <set> <shared_mutex> <string> <string_view> <unordered_map> <vector>)
endif()

if(BUILD_TOOLS)
  add_executable(bridge-cli tools/bridge_cli.cpp)
  target_link_libraries(bridge-cli PRIVATE bridge)
endif()

if(BUILD_TESTING)
  enable_testing()
endif()
# DSPs and decoders of our own, each on its own. They need nothing but the compiler. See docs/native-plugins.md
add_subdirectory(native)
# foobar2000 components compiled for Linux, and the program that runs them. See docs/native-components.md
option(NATIVE_COMPONENTS "Build components for Linux with the foobar2000 SDK" ON)
if(NATIVE_COMPONENTS)
  add_subdirectory(native/component)
  file(GLOB folders CONFIGURE_DEPENDS native/components/*/CMakeLists.txt)
  set(INCLUDED_COMPONENTS)
  foreach(folder ${folders})
    cmake_path(GET folder PARENT_PATH folder)
    add_subdirectory(${folder})
    cmake_path(GET folder FILENAME component)
    list(APPEND INCLUDED_COMPONENTS ${component})
  endforeach()
endif()

# Playback and the library. The Wine test image does without them.
option(AUDIO "Build the audio engine and library (needs FFmpeg, alsa-lib, soxr, libdbus, SQLite and TagLib)" ON)
if(AUDIO)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SQLITE REQUIRED IMPORTED_TARGET sqlite3)
  pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
  add_library(library STATIC src/library/database.cpp src/library/library.cpp src/library/playlist_store.cpp
                             src/library/tag_file.cpp src/library/watcher.cpp src/library/file_operations.cpp src/library/statistics_store.cpp)
  target_compile_definitions(library PRIVATE APP_NAME="${APP_NAME}")
  target_link_libraries(library PUBLIC core Threads::Threads PRIVATE native PkgConfig::SQLITE PkgConfig::TAGLIB)
  if(USE_PCH)
    target_precompile_headers(library PRIVATE
      <atomic> <cstdint> <filesystem> <functional> <map> <memory> <mutex>
      <optional> <string> <string_view> <unordered_map> <vector>)
  endif()
  pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)
  pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
  pkg_check_modules(SOXR REQUIRED IMPORTED_TARGET soxr)
  pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
  add_library(audio STATIC src/audio/native_source.cpp src/audio/stream.cpp src/audio/download.cpp src/audio/ogg_songs.cpp src/audio/component_source.cpp src/audio/samples.cpp
                           src/audio/cue.cpp src/audio/replaygain.cpp src/audio/loudness.cpp src/audio/equalizer.cpp src/audio/resampler.cpp src/audio/resampler_dsp.cpp src/audio/standard_dsps.cpp
                           src/audio/alsa_output.cpp src/audio/reservation.cpp src/audio/player.cpp)
  # Without these, ALSA still reaches either server through its plugins.
  pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3)
  pkg_check_modules(JACK IMPORTED_TARGET jack)
  target_sources(audio PRIVATE src/audio/open_output.cpp src/audio/ring_output.cpp)
  if(PIPEWIRE_FOUND)
    target_sources(audio PRIVATE src/audio/pipewire_output.cpp)
    set_source_files_properties(src/audio/pipewire_output.cpp PROPERTIES COMPILE_OPTIONS "-Wno-conversion;-Wno-pedantic;-Wno-missing-field-initializers")
    target_compile_definitions(audio PRIVATE HAVE_PIPEWIRE)
    target_link_libraries(audio PRIVATE PkgConfig::PIPEWIRE)
  endif()
  if(JACK_FOUND)
    target_sources(audio PRIVATE src/audio/jack_output.cpp)
    target_compile_definitions(audio PRIVATE HAVE_JACK)
    target_link_libraries(audio PRIVATE PkgConfig::JACK)
  endif()
  target_compile_definitions(audio PRIVATE APP_NAME="${APP_NAME}" APP_VERSION="${PROJECT_VERSION}")
  target_link_libraries(audio PUBLIC bridge native PRIVATE core PkgConfig::FFMPEG PkgConfig::ALSA PkgConfig::DBUS PkgConfig::SOXR)
  if(USE_PCH)
    target_precompile_headers(audio PRIVATE
      <algorithm> <atomic> <chrono> <cmath> <condition_variable> <cstdint> <cstring>
      <deque> <functional> <map> <memory> <mutex> <optional> <string> <thread> <vector>)
    if(PIPEWIRE_FOUND)
      set_source_files_properties(src/audio/pipewire_output.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endif()
  endif()
  if(BUILD_TOOLS)
    add_executable(luvar-play tools/luvar_play.cpp)
    target_link_libraries(luvar-play PRIVATE audio)
  endif()
  # What needs both the library and the audio engine.
  add_library(convert STATIC src/convert/encoder.cpp src/convert/program.cpp src/convert/converter.cpp src/convert/batch.cpp src/convert/gain_scan.cpp src/convert/verify.cpp src/convert/video_file.cpp src/library/read_tracks.cpp)
  target_link_libraries(convert PUBLIC library audio PRIVATE PkgConfig::FFMPEG)
  if(USE_PCH)
    target_precompile_headers(convert PRIVATE
      <algorithm> <atomic> <chrono> <cstdint> <functional> <map> <memory> <mutex>
      <optional> <string> <vector>)
    set_source_files_properties(src/convert/video_file.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  endif()
  if(BUILD_TOOLS)
    add_executable(luvar-library tools/luvar_library.cpp)
    target_link_libraries(luvar-library PRIVATE convert)
    add_executable(luvar-convert tools/luvar_convert.cpp)
    target_link_libraries(luvar-convert PRIVATE convert)
  endif()

  pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
  add_library(components STATIC src/components/archive.cpp src/components/components.cpp src/components/sources.cpp src/components/take_over.cpp)
  target_include_directories(components PRIVATE native/components)
  target_link_libraries(components PUBLIC audio core PRIVATE PkgConfig::ZLIB)

  option(UI "Build the graphical interface (needs Qt 6.4)" ON)
  if(UI)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets DBus Network)
    add_library(ui STATIC src/ui/controller.cpp src/ui/component_windows.cpp src/ui/component_view.cpp src/ui/component_visual.cpp src/ui/playlist_view.cpp src/ui/playlist_columns.cpp src/ui/dialogs.cpp src/ui/properties.cpp src/ui/album_list.cpp src/ui/facets.cpp src/ui/library_actions.cpp
                          src/ui/panels.cpp src/ui/covers.cpp src/ui/web.cpp src/ui/described_view.cpp src/ui/described_page.cpp src/ui/described_tree.cpp src/ui/described_text.cpp src/ui/described_panel.cpp src/ui/spectrum.cpp src/ui/visualisation.cpp src/ui/hearing.h src/ui/render.cpp src/ui/waveform.cpp src/ui/on_top.cpp src/ui/remote.cpp src/ui/radio_window.cpp src/ui/fuzzy_box.cpp src/ui/equalizer_window.cpp src/ui/resampler_window.cpp src/ui/dsp_windows.cpp src/ui/native_dsp_window.cpp src/ui/component_pages.cpp src/ui/tag_question.cpp
                          src/ui/file_dialogs.cpp src/ui/foreign_drop.cpp src/ui/file_history.cpp src/ui/file_pictures.cpp src/ui/gain_page.cpp src/ui/context_menu.cpp src/ui/menus.cpp src/ui/shortcuts.cpp src/ui/layout.cpp src/ui/main_window.cpp src/ui/toolbar_header.cpp src/ui/toolbar_parts.cpp src/ui/icons.cpp
                          src/ui/places.cpp src/ui/mpris.cpp src/ui/tray.cpp src/ui/global_keys.cpp src/ui/look.cpp src/ui/theme.cpp src/ui/notifications.cpp src/ui/awake.cpp src/ui/advanced.cpp src/ui/preference_pages.cpp src/ui/file_types.cpp src/ui/secrets.cpp
                          src/ui/columns/fcl.cpp src/ui/columns/frame.cpp src/ui/columns/import.cpp src/ui/columns/interface.cpp src/ui/columns/item_details.cpp
                          src/ui/columns/styling.cpp src/ui/fth.cpp src/ui/fth_import.cpp)
    include(src/ui/script/script.cmake)
    set_target_properties(ui PROPERTIES AUTOMOC ON)
    qt_add_resources(ui pictures PREFIX / BASE packaging FILES packaging/icon.png) # made from icon.svg
    qt_add_resources(ui help PREFIX / BASE docs FILES docs/titleformat.md docs/query.md)
    target_link_libraries(ui PUBLIC convert components Qt6::Widgets Qt6::DBus PRIVATE Qt6::Network PkgConfig::DBUS)
    target_compile_definitions(ui PRIVATE APP_VERSION="${PROJECT_VERSION}")
    if(USE_PCH)
      target_precompile_headers(ui PRIVATE
        <algorithm> <atomic> <chrono> <cmath> <cstdint> <functional> <map> <memory>
        <mutex> <optional> <set> <string> <unordered_map> <vector>
        <QAction> <QApplication> <QCheckBox> <QComboBox> <QDialog> <QDialogButtonBox>
        <QDir> <QElapsedTimer> <QFile> <QFileInfo> <QHeaderView> <QHBoxLayout> <QImage>
        <QJsonArray> <QJsonDocument> <QJsonObject> <QLabel> <QLineEdit> <QMenu>
        <QMessageBox> <QObject> <QPainter> <QPixmap> <QPointer> <QPushButton> <QSettings>
        <QString> <QStringList> <QThreadPool> <QTimer> <QTreeView> <QTreeWidget>
        <QVBoxLayout> <QWidget>)
      set_source_files_properties(src/ui/columns/fcl.cpp src/ui/fth.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endif()
    add_executable(player-ui src/ui/main.cpp)
    set_target_properties(player-ui PROPERTIES OUTPUT_NAME "${APP_NAME}")
    target_link_libraries(player-ui PRIVATE ui)
    target_compile_definitions(player-ui PRIVATE APP_ID="${APP_ID}" APP_VERSION="${PROJECT_VERSION}")

    if(BUILD_TOOLS)
      add_executable(luvar-render tools/luvar_render.cpp)
      target_link_libraries(luvar-render PRIVATE ui)
    endif()
    # The conversion of pixels is worth it
    set_source_files_properties(src/convert/video_file.cpp PROPERTIES COMPILE_OPTIONS "-O3")

    include(GNUInstallDirs)
    install(TARGETS player-ui)
    foreach(platform x64 Win32) # where tools/build-worker.sh puts them; the test component stays out
      install(DIRECTORY worker/build/${platform} DESTINATION lib/${APP_NAME}/worker OPTIONAL
              FILES_MATCHING PATTERN "luvar-worker*.exe" PATTERN "shared.dll")
    endforeach()
    if(NATIVE_COMPONENTS AND TARGET luvar-host)
      install(TARGETS luvar-host RUNTIME DESTINATION lib/${APP_NAME})
      foreach(component ${INCLUDED_COMPONENTS})
        install(TARGETS ${component} LIBRARY DESTINATION lib/${APP_NAME}/components/${component})
      endforeach()
    endif()
    configure_file(packaging/app.desktop.in ${APP_ID}.desktop @ONLY)
    configure_file(packaging/app.metainfo.xml.in ${APP_ID}.metainfo.xml @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/${APP_ID}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/${APP_ID}.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    install(FILES packaging/icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME ${APP_ID}.svg)
    install(FILES LICENSE THIRD-PARTY-NOTICES.md worker/LICENSE.foobar-dsp-host worker/sdk/sdk-license.txt worker/sdk/pfc/pfc-license.txt
            DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/${APP_ID})
  endif()
endif()

if(BUILD_TESTING)
if(AUDIO)
  add_executable(audio-test tests/audio_test.cpp)
  target_link_libraries(audio-test PRIVATE audio native-decoder-template PkgConfig::FFMPEG)
  foreach(t samples files gapless controls ahead dsps changing-dsps formats errors broken-outputs gain replaygain loudness equalizer cue resampling resampler-dsp native-decoder limiters channels crossfader silence fading usb sink-names next volume ogg streams dsd dynamics)
    add_test(NAME audio.${t} COMMAND audio-test ${t})
    set_tests_properties(audio.${t} PROPERTIES TIMEOUT 60)
  endforeach()
  add_executable(components-test tests/components_test.cpp)
  target_link_libraries(components-test PRIVATE components PkgConfig::ZLIB)
  foreach(t archive store chain decoders commands)
    add_test(NAME components.${t} COMMAND components-test ${t} $<TARGET_FILE:fake-worker>)
    set_tests_properties(components.${t} PROPERTIES TIMEOUT 60)
  endforeach()
  add_executable(library-test tests/library_test.cpp)
  target_link_libraries(library-test PRIVATE library PkgConfig::SQLITE)
  add_test(NAME library COMMAND library-test)
  set_tests_properties(library PROPERTIES TIMEOUT 60)
  find_program(FFMPEG_PROGRAM ffmpeg)
  find_package(Python3 COMPONENTS Interpreter)
  if(BUILD_TOOLS AND FFMPEG_PROGRAM AND Python3_FOUND) # they make the test files
    add_test(NAME library.files COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/library_files_test.py $<TARGET_FILE:luvar-library>)
    add_test(NAME convert COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/convert_test.py $<TARGET_FILE:luvar-convert> $<TARGET_FILE:luvar-library>)
    add_test(NAME radio COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/radio_test.py $<TARGET_FILE:luvar-play> $<TARGET_FILE:fake-worker>)
    set_tests_properties(library.files convert radio PROPERTIES TIMEOUT 120)
    # libvorbis leaks when it sets up 5.1, with FFmpeg's own program too.
    set_tests_properties(convert PROPERTIES ENVIRONMENT "LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endif()
endif()
# Qt is not built with the thread sanitizer, which then cannot see how it passes data between threads.
if(AUDIO AND UI AND NOT SANITIZE_THREAD)
  add_executable(ui-test tests/ui_test.cpp)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
  target_link_libraries(ui-test PRIVATE ui Qt6::Test)
  set_target_properties(ui-test PROPERTIES AUTOMOC ON)
  add_executable(default-ui-test tests/default_ui_test.cpp) # columns, playlists, properties and the elements of layouts
  target_link_libraries(default-ui-test PRIVATE ui)
  foreach(t columns dropping properties sections elements themes visuals autoplaylists file_pictures gains crossing commands scratchbox)
    add_test(NAME ui.default_${t} COMMAND default-ui-test ${t})
    set_tests_properties(ui.default_${t} PROPERTIES TIMEOUT 60 ENVIRONMENT
      "QT_QPA_PLATFORM=offscreen;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endforeach()
  foreach(t menus renamed utilities rendering arrows radio stations equalizer network ask_servers web_parts described_component described_page described_tree described_text unread foreign_playlist playlists removed_lists opening filtering playback output_failure resuming awake folders typing toolbar more_toolbars toolbar_header attached own_buttons format_help counts same_album_list album_sections facets more_panels waveform library layout panels groups gaps visualisation components component_visuals component_commands inserted background effect_panels dsp_switches quiet_decoder files convert_afar convert_dsps undo_files context_menu statistics preferences decoding device_options gain places containing_folder look advanced tagging shortcuts global_keys on_top mpris tray notifications secrets)
    add_test(NAME ui.${t} COMMAND ui-test ${t} ${CMAKE_SOURCE_DIR}/docs/parity/menus.yaml $<TARGET_FILE:fake-worker>)
    set_tests_properties(ui.${t} PROPERTIES TIMEOUT 60 ENVIRONMENT
      "QT_QPA_PLATFORM=offscreen;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endforeach()
  set_tests_properties(ui.mpris ui.awake ui.containing_folder ui.tray ui.global_keys ui.notifications ui.secrets PROPERTIES SKIP_RETURN_CODE 77) # without dbus-daemon
  if(BUILD_TOOLS AND FFMPEG_PROGRAM AND Python3_FOUND)
    add_test(NAME render COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/render_test.py $<TARGET_FILE:luvar-render>)
    set_tests_properties(render PROPERTIES TIMEOUT 120 ENVIRONMENT "LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endif()
  find_program(XVFB_RUN xvfb-run)
  if(XVFB_RUN) # the icon itself, which Qt does not show without a display
    add_test(NAME ui.tray_shown COMMAND ${XVFB_RUN} -a $<TARGET_FILE:ui-test> tray_shown -)
    set_tests_properties(ui.tray_shown PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77 ENVIRONMENT
      "QT_QPA_PLATFORM=xcb;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
    add_test(NAME ui.described_drag COMMAND ${XVFB_RUN} -a $<TARGET_FILE:ui-test> described_drag - $<TARGET_FILE:fake-worker>)
    set_tests_properties(ui.described_drag PROPERTIES TIMEOUT 60 ENVIRONMENT
      "QT_QPA_PLATFORM=xcb;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endif()
  if(Python3_FOUND)
    add_test(NAME ui.quit COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/quit_test.py $<TARGET_FILE:player-ui>)
    set_tests_properties(ui.quit PROPERTIES TIMEOUT 120 ENVIRONMENT "LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endif()
  add_test(NAME ui.memory COMMAND ui-test memory 2000) # scans again and again: nothing may hold on to an old library
  set_tests_properties(ui.memory PROPERTIES TIMEOUT 120 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
endif()
if(AUDIO AND UI AND NOT SANITIZE_THREAD)
  add_executable(columns-test tests/columns_test.cpp)
  target_link_libraries(columns-test PRIVATE ui)
  foreach(t reading refusing styling levels frames switching planning importing themes theme_import)
    add_test(NAME columns.${t} COMMAND columns-test ${t})
    set_tests_properties(columns.${t} PROPERTIES TIMEOUT 60 ENVIRONMENT
      "QT_QPA_PLATFORM=offscreen;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endforeach()
  add_executable(script-test tests/script_test.cpp)
  target_link_libraries(script-test PRIVATE ui)
  target_compile_definitions(script-test PRIVATE GJS_ENGINE="${CMAKE_SOURCE_DIR}/tests/gjs_engine.js")
  foreach(t drawing text pictures files clock objects playlists no_engine language samples panel limits window)
    add_test(NAME script.${t} COMMAND script-test ${t})
    set_tests_properties(script.${t} PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77 ENVIRONMENT
      "QT_QPA_PLATFORM=offscreen;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endforeach()
endif()
add_executable(core-test tests/core_test.cpp)
target_link_libraries(core-test PRIVATE core)
target_compile_definitions(core-test PRIVATE APP_NAME="${APP_NAME}" APP_VERSION="${PROJECT_VERSION}")
foreach(t text titleformat query playlists playback playlist_files fpl moved_files file_names fields statistics)
  add_test(NAME core.${t} COMMAND core-test ${t})
  set_tests_properties(core.${t} PROPERTIES TIMEOUT 60)
endforeach()
add_executable(fake-worker tests/fake_worker.cpp)
target_include_directories(fake-worker PRIVATE src)
add_executable(bridge-test tests/bridge_test.cpp)
target_link_libraries(bridge-test PRIVATE bridge)
foreach(t codec round_trip panels switching format_change audio_during_dialog failures recovery other_chain loaded_files wine_prefix decoding described native)
  add_test(NAME bridge.${t} COMMAND bridge-test $<TARGET_FILE:fake-worker> ${t})
  set_tests_properties(bridge.${t} PROPERTIES TIMEOUT 30)
endforeach()

# A made-up music server, and what drives components against it. The comparison itself needs a component, see tests/navidrome_test.py
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME navidrome.server COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/navidrome_server_test.py)
  add_executable(navidrome-driver tests/navidrome_driver.cpp)
  target_link_libraries(navidrome-driver PRIVATE bridge)
  add_test(NAME navidrome.driver COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/navidrome_driver_test.py $<TARGET_FILE:navidrome-driver> $<TARGET_FILE:fake-worker>)
  set_tests_properties(navidrome.server navidrome.driver PROPERTIES TIMEOUT 60)
  if(TARGET ui-test AND NATIVE_COMPONENTS)
    add_dependencies(ui-test luvar-host foo_navidrome)
    add_test(NAME navidrome.player COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/navidrome_player_test.py $<TARGET_FILE:ui-test> ${CMAKE_SOURCE_DIR}/docs/parity/menus.yaml)
    set_tests_properties(navidrome.player PROPERTIES TIMEOUT 200 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LSAN_OPTIONS=print_suppressions=0:suppressions=${CMAKE_SOURCE_DIR}/tests/leaks.txt")
  endif()
endif()

# Components compiled for Linux, in the program that runs them
if(NATIVE_COMPONENTS)
  add_executable(native-test tests/native_test.cpp)
  target_link_libraries(native-test PRIVATE bridge)
  add_dependencies(native-test luvar-host foo_dsp_fixture foo_dsp_example foo_described_settings)
  add_executable(description-test tests/description_test.cpp native/component/description.cpp)
  target_include_directories(description-test PRIVATE native/component)
  add_test(NAME native.description COMMAND description-test)
  foreach(t dsps decoding tracks switching folders covers listening configuring pages library crashes ending)
    add_test(NAME native.${t} COMMAND native-test $<TARGET_FILE:luvar-host> $<TARGET_FILE:foo_dsp_fixture> ${t})
    set_tests_properties(native.${t} PROPERTIES TIMEOUT 120)
  endforeach()
  foreach(t described described_dialog)
    add_test(NAME native.${t} COMMAND native-test $<TARGET_FILE:luvar-host> $<TARGET_FILE:foo_described_settings> ${t})
  endforeach()
  add_test(NAME native.example COMMAND native-test $<TARGET_FILE:luvar-host> $<TARGET_FILE:foo_dsp_example> example)
  if(NOT SANITIZE AND NOT SANITIZE_THREAD) # as an author does it, with nothing of this build
    add_test(NAME native.outside COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_SOURCE_DIR} -DBUILD=${CMAKE_BINARY_DIR}/outside -DGENERATOR=${CMAKE_GENERATOR}
      -DLAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER} -P ${CMAKE_SOURCE_DIR}/tests/outside.cmake)
    set_tests_properties(native.outside PROPERTIES TIMEOUT 400)
  endif()
endif()

add_executable(tags-test tests/tags_test.cpp src/tags/tags.cpp)
target_include_directories(tags-test PRIVATE src)
add_test(NAME tags COMMAND tags-test)
endif()

# Needs Wine, a display, and the Windows binaries from worker/build.ps1.
if(BUILD_WINE_TEST)
  add_executable(wine-test tests/wine_test.cpp)
  target_link_libraries(wine-test PRIVATE bridge)
endif()
