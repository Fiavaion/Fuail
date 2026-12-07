cmake_minimum_required(VERSION 3.25)

project(fuail VERSION 0.0.1 LANGUAGES C CXX) # C for miniz.c

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(cmake/dependencies.cmake)
include(cmake/first_party.cmake)

enable_testing()

add_subdirectory(fuail-core)
add_subdirectory(fuail-render)
add_subdirectory(fuail-app)
add_subdirectory(fuail-cli)
add_subdirectory(tests)
add_subdirectory(tools/spike_a)
