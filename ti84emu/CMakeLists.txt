cmake_minimum_required(VERSION 3.20)
project(ti84emu VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(EMU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tilem-emu")
set(THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Vendored TilEm2 libtilemcore (LGPL-2.1+)
set(TILEM_CORE_SRCS
    "${EMU_DIR}/calcs.c"
    "${EMU_DIR}/z80.c"
    "${EMU_DIR}/state.c"
    "${EMU_DIR}/rom.c"
    "${EMU_DIR}/flash.c"
    "${EMU_DIR}/link.c"
    "${EMU_DIR}/keypad.c"
    "${EMU_DIR}/lcd.c"
    "${EMU_DIR}/cert.c"
    "${EMU_DIR}/md5.c"
    "${EMU_DIR}/timers.c"
    "${EMU_DIR}/monolcd.c"
    "${EMU_DIR}/graylcd.c"
    "${EMU_DIR}/grayimage.c"
    "${EMU_DIR}/graycolor.c"
)

file(GLOB TILEM_MODEL_SRCS CONFIGURE_DEPENDS
    "${EMU_DIR}/x1/*.c"
    "${EMU_DIR}/x2/*.c"
    "${EMU_DIR}/x3/*.c"
    "${EMU_DIR}/x4/*.c"
    "${EMU_DIR}/x5/*.c"
    "${EMU_DIR}/x6/*.c"
    "${EMU_DIR}/x7/*.c"
    "${EMU_DIR}/xn/*.c"
    "${EMU_DIR}/xp/*.c"
    "${EMU_DIR}/xs/*.c"
    "${EMU_DIR}/xz/*.c"
)

add_library(tilemcore STATIC ${TILEM_CORE_SRCS} ${TILEM_MODEL_SRCS})
target_include_directories(tilemcore
    PUBLIC  "${EMU_DIR}"
    PRIVATE "${SRC_DIR}"
)
target_compile_definitions(tilemcore PRIVATE HAVE_CONFIG_H)
if(MSVC)
    target_compile_definitions(tilemcore PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(tilemcore PRIVATE /w)
else()
    target_compile_options(tilemcore PRIVATE -w)
endif()

# Dedicated stb_image_write compilation unit (warnings suppressed)
add_library(stb_image_write STATIC "${SRC_DIR}/stb_image_write_impl.c")
target_include_directories(stb_image_write PUBLIC "${THIRD_PARTY_DIR}")
if(MSVC)
    target_compile_definitions(stb_image_write PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(stb_image_write PRIVATE /w)
else()
    target_compile_options(stb_image_write PRIVATE -w)
endif()

# Shared Z80 disassembler & symbol table library (strict warnings)
add_library(ti84_z80dis STATIC "${SRC_DIR}/z80dis.c")
target_include_directories(ti84_z80dis PUBLIC "${SRC_DIR}")
if(MSVC)
    target_compile_definitions(ti84_z80dis PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(ti84_z80dis PRIVATE /W3)
else()
    target_compile_options(ti84_z80dis PRIVATE -Wall -Wextra)
endif()

# ti84emu CLI executable (strict warnings on own source files)
add_executable(ti84emu
    "${SRC_DIR}/main.c"
    "${SRC_DIR}/keys.c"
    "${SRC_DIR}/screen.c"
    "${SRC_DIR}/ti8xp.c"
)
target_include_directories(ti84emu PRIVATE "${SRC_DIR}" "${THIRD_PARTY_DIR}")
target_compile_definitions(ti84emu PRIVATE HAVE_CONFIG_H)
if(MSVC)
    target_compile_definitions(ti84emu PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(ti84emu PRIVATE /W3)
else()
    target_compile_options(ti84emu PRIVATE -Wall -Wextra)
endif()

target_link_libraries(ti84emu PRIVATE tilemcore stb_image_write ti84_z80dis)
if(NOT WIN32)
    target_link_libraries(ti84emu PRIVATE m)
endif()

install(TARGETS ti84emu RUNTIME DESTINATION bin)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(
    NAME ti84emu_suite
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.py" "$<TARGET_FILE:ti84emu>"
)
