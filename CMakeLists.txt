cmake_minimum_required(VERSION 3.20)
project(ti84-tools VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

enable_testing()

add_subdirectory(ti84emu)
add_subdirectory(ti84dis)
