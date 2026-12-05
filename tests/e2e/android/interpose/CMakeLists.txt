cmake_minimum_required(VERSION 3.21)
project(android_interpose_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)
find_package(nekomata CONFIG REQUIRED)
include("${nekomata_DIR}/nekomata.cmake")

# GENERATION stands in for an edit of hot.cpp: the host is built once at 0,
# later values only rebuild and publish through hot_reload.
add_library(interpose_host SHARED core.cpp)
nekomata_add_reload_unit(hot_code SOURCES hot.cpp)
target_compile_definitions(hot_code PRIVATE GENERATION=${GENERATION})
nekomata_add_reload_group(hot UNITS hot_code GROUP_ID hot MODE INTERPOSE
  HOST_TARGET interpose_host OFFER_ROOT "${OFFER_ROOT}" EXPECTED_REDIRECTS_FILE hot.redirects)
target_link_libraries(interpose_host PRIVATE hot)

add_executable(android_interpose main.cpp)
target_link_libraries(android_interpose PRIVATE nekomata::neko interpose_host)
# Fault injection is confined to the fixture executable, never the package.
target_link_options(android_interpose PRIVATE "-Wl,--wrap=mprotect")
