cmake_minimum_required(VERSION 3.21)
project(android_interpose_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)
find_package(nekomata CONFIG REQUIRED)

# The host exports its symbols, keeps a build ID and reserves a patchable
# prologue in every function.
add_library(interpose_host SHARED core.cpp hot.cpp)
target_compile_options(interpose_host PRIVATE -fpatchable-function-entry=4)
target_link_options(interpose_host PRIVATE -Wl,--build-id=sha1)

# One generation: hot.cpp recompiled after an edit, linked against the host.
add_library(interpose_generation SHARED hot.cpp)
target_compile_definitions(interpose_generation PRIVATE GENERATION=${GENERATION})
target_link_libraries(interpose_generation PRIVATE interpose_host)

add_executable(android_interpose main.cpp)
target_link_libraries(android_interpose PRIVATE nekomata::neko interpose_host)
