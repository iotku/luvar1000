cmake_minimum_required(VERSION 3.25)

# The only place the product name is defined.
set(APP_NAME "luvar1000" CACHE STRING "Product name shown to users")

project(player VERSION 0.0.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
option(SANITIZE_THREAD "Build with the thread sanitizer" OFF)
add_compile_options(-Wall -Wextra -Wconversion -Wno-sign-conversion)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
elseif(SANITIZE_THREAD)
  add_compile_options(-fsanitize=thread)
  add_link_options(-fsanitize=thread)
endif()
find_package(Threads REQUIRED)

add_library(bridge STATIC src/bridge/worker_client.cpp src/bridge/chain_host.cpp)
target_include_directories(bridge PUBLIC src)
target_compile_definitions(bridge PUBLIC APP_NAME="${APP_NAME}")
target_link_libraries(bridge PUBLIC Threads::Threads)

add_executable(bridge-cli tools/bridge_cli.cpp)
target_link_libraries(bridge-cli PRIVATE bridge)

enable_testing()
add_executable(fake-worker tests/fake_worker.cpp)
target_include_directories(fake-worker PRIVATE src)
add_executable(bridge-test tests/bridge_test.cpp)
target_link_libraries(bridge-test PRIVATE bridge)
foreach(t codec round_trip format_change audio_during_dialog failures recovery wine_prefix decoding)
  add_test(NAME bridge.${t} COMMAND bridge-test $<TARGET_FILE:fake-worker> ${t})
  set_tests_properties(bridge.${t} PROPERTIES TIMEOUT 30)
endforeach()

add_executable(tags-test tests/tags_test.cpp src/tags/tags.cpp)
target_include_directories(tags-test PRIVATE src)
add_test(NAME tags COMMAND tags-test)

# Needs Wine, a display, and the Windows binaries from worker/build.ps1.
add_executable(wine-test tests/wine_test.cpp)
target_link_libraries(wine-test PRIVATE bridge)
