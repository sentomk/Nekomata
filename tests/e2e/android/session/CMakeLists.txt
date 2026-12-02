cmake_minimum_required(VERSION 3.21)
project(android_reload_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)
find_package(nekomata CONFIG REQUIRED)
include("${nekomata_DIR}/nekomata.cmake")

nekomata_add_reload_unit(counter_code SOURCES module.cpp)
target_compile_definitions(counter_code PRIVATE STEP=${STEP})
nekomata_add_reload_group(counter UNITS counter_code GROUP_ID counter
  ABI_ID "${COUNTER_ABI}" EXPORT_HEADER module.hpp ENTRIES advance
  PLT_HEADER slots.hpp MANIFEST_PATH counter/latest OFFER_ROOT "${OFFER_ROOT}")
target_link_options(counter_module PRIVATE -Wl,-soname,libcounter.so)
add_library(android_test_host SHARED host.cpp)
target_link_libraries(android_test_host PRIVATE nekomata::neko counter)
add_executable(android_session main.cpp)
target_link_libraries(android_session PRIVATE android_test_host)
