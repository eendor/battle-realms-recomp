cmake_minimum_required(VERSION 3.22)
project(battle_realms_recomp LANGUAGES C)

if(NOT DEFINED RECOMP_LIB OR NOT EXISTS "${RECOMP_LIB}")
    message(FATAL_ERROR
        "The recompiled image archive was not found at '${RECOMP_LIB}'.\n"
        "Build it first:  pwsh -File recomp/build_recomp.ps1")
endif()

set(RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../recomp/runtime")
set(GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../build/recomp/src")

# The runtime is compiled here rather than taken from the archive on purpose.
# The generated import stubs are weak definitions of the same symbols, and if
# the stub object is pulled from the archive first the linker stops looking for
# the strong host implementation. Compiling the runtime into this target makes
# the strong definitions win, and the archive supplies the generated guest code.
file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS "${RUNTIME_DIR}/*.c")
# recomp_main.c provides a command-line entry point for the device harness and
# has no place in a shared library.
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "recomp_main\\.c$")

add_library(recompjni SHARED
    src/main/cpp/jni_boot.c
    ${RUNTIME_SOURCES}
)

target_include_directories(recompjni PRIVATE
    "${RUNTIME_DIR}"
    "${GENERATED_DIR}"
)

target_compile_options(recompjni PRIVATE
    -O2
    -fno-strict-aliasing
    -fwrapv
    -Wno-unused-label
)

# Guest addresses still resolve through the exported symbols (dladdr can name
# a fault), but calls within the one shared library need not go through PLT.
target_link_options(recompjni PRIVATE -Wl,-Bsymbolic-functions)

target_link_libraries(recompjni PRIVATE "${RECOMP_LIB}" log m android EGL GLESv3 OpenSLES)
