# A component of your own begins as a copy of this folder:
#   cmake -B build -DLUVAR1000=/path/to/luvar1000 && cmake --build build -j$(nproc) --target foo_dsp_example-package
cmake_minimum_required(VERSION 3.22)
project(foo_dsp_example CXX)
if(NOT COMMAND add_component)
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
  endif()
  set(LUVAR1000 "" CACHE PATH "The source of the player, for the SDK and native/component")
  include("${LUVAR1000}/native/component/component.cmake")
endif()

add_component(foo_dsp_example foo_dsp_example.cpp)
add_component_description(foo_dsp_example foo_dsp_example.qml)
add_component_package(foo_dsp_example)
