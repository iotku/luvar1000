include(component.cmake)

# Runs them, for the player: the parts of the worker that have nothing to do with Windows, and what is different here
set(WORKER "${PROJECT_SOURCE_DIR}/worker")
add_executable(luvar-host main_linux.cpp files_linux.cpp services_linux.cpp described.cpp description.cpp described_settings.cpp advanced.cpp dialogs.cpp library.cpp
  "${WORKER}/worker.cpp" "${WORKER}/commands.cpp" "${WORKER}/formatting.cpp" "${WORKER}/host_config.cpp" "${WORKER}/host_files.cpp"
  "${WORKER}/host_player.cpp" "${WORKER}/host_playlists.cpp" "${WORKER}/places.cpp" "${WORKER}/remote.cpp" "${WORKER}/services.cpp"
  "${WORKER}/sound.cpp" "${PROJECT_SOURCE_DIR}/src/tags/tags.cpp")
target_include_directories(luvar-host PRIVATE "${WORKER}")
target_link_libraries(luvar-host PRIVATE component_entry component_sdk core Threads::Threads ${CMAKE_DL_LIBS})

if(BUILD_TESTING)
  add_component(foo_dsp_fixture "${WORKER}/fixture/fixture.cpp")
  add_component(foo_described_settings "${PROJECT_SOURCE_DIR}/tests/described/foo_described_settings.cpp")
  add_component_description(foo_described_settings "${PROJECT_SOURCE_DIR}/tests/described/foo_described_settings.qml")
  add_subdirectory(example)
endif()
