# https://github.com/phw/foo_listenbrainz2, tried with 939bcd2. Needs nlohmann_json. See ../README.md
cmake_minimum_required(VERSION 3.22)
project(foo_listenbrainz2 CXX)
set(SOURCE "" CACHE PATH "Where the source of foo_listenbrainz2 is")
include("${CMAKE_CURRENT_LIST_DIR}/../../component/component.cmake")
find_package(nlohmann_json REQUIRED)

port_component(foo_listenbrainz2
  SOURCE "${SOURCE}/src"
  WITHOUT_CLASSES lbz_preferences_page_instance lbz_preferences_page_impl
  DESCRIPTION page.qml
  OLDER_SETTINGS)
target_link_libraries(foo_listenbrainz2 PRIVATE nlohmann_json::nlohmann_json)
add_component_package(foo_listenbrainz2)
