# https://github.com/stuerp/foo_input_pmd, tried with 632622b. See ../README.md
cmake_minimum_required(VERSION 3.22)
project(foo_input_pmd CXX)
set(SOURCE "" CACHE PATH "Where the source of foo_input_pmd is")
include("${CMAKE_CURRENT_LIST_DIR}/../../component/component.cmake")

port_component(foo_input_pmd
  SOURCE "${SOURCE}"
  WITHOUT_FILES Preferences.cpp
  INCLUDE . PMD PMD/ymfm
  EXTRA linux.cpp
  DESCRIPTION page.qml
  CODE_PAGE 932) # the files are Japanese
add_component_package(foo_input_pmd)
