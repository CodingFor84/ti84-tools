cmake_minimum_required(VERSION 3.20)
project(ti84dis VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_executable(ti84dis
    "${CMAKE_CURRENT_SOURCE_DIR}/src/main.c"
)

if(TARGET ti84_z80dis)
    target_link_libraries(ti84dis PRIVATE ti84_z80dis)
else()
    target_sources(ti84dis PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../ti84emu/src/z80dis.c")
    target_include_directories(ti84dis PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../ti84emu/src")
endif()

if(MSVC)
    target_compile_definitions(ti84dis PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(ti84dis PRIVATE /W3)
else()
    target_compile_options(ti84dis PRIVATE -Wall -Wextra)
endif()

install(TARGETS ti84dis RUNTIME DESTINATION bin)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(
    NAME ti84dis_suite
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.py" "$<TARGET_FILE:ti84dis>"
)
