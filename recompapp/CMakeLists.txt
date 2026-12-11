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

# Generate aliases so every D3D call follows the EGL context that owns it.
# Do not link the system EGL/GLES stubs: an unmapped call must fail at link time.
set(ENTRY_LIST "${RUNTIME_DIR}/gles_calls.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ENTRY_LIST}")
file(STRINGS "${ENTRY_LIST}" GPU_CALLS REGEX "^BR_")
set(ALIASES "")
foreach(CALL IN LISTS GPU_CALLS)
    string(REGEX MATCH "(egl|gl)[A-Z][A-Za-z0-9]+" ENTRY "${CALL}")
    string(APPEND ALIASES "#define ${ENTRY} br_gpu.${ENTRY}\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/gles_redirect.h" CONTENT "${ALIASES}")
add_library(brglue SHARED src/main/cpp/mesa_android.c)
target_link_libraries(brglue PRIVATE android)
target_compile_definitions(recompjni PRIVATE RECOMP_PACKAGED_GPU=1)
target_include_directories(recompjni PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${RUNTIME_DIR}"
    "${GENERATED_DIR}"
)

target_compile_options(recompjni PRIVATE
    -O3
    -mtune=cortex-a76   # scheduling only: runs on every arm64-v8a CPU
    -fno-strict-aliasing
    -fwrapv
    -Wno-unused-label
)

# Guest addresses still resolve through the exported symbols (dladdr can name
# a fault), but calls within the one shared library need not go through PLT.
target_link_options(recompjni PRIVATE -Wl,-Bsymbolic-functions)

target_link_libraries(recompjni PRIVATE "${RECOMP_LIB}" log m android dl OpenSLES)
