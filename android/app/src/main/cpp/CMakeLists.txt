cmake_minimum_required(VERSION 3.22.1)
project(pbr_android LANGUAGES C ASM)

set(PBR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
set(PBR_RT_DIR "${PBR_ROOT}/recomp/runtime")
set(PBR_GEN_DIR "${PBR_ROOT}/build/recomp/gen" CACHE PATH "Generated C sources from user's RPBP01 disc")
set(SDL2_SRC_DIR "" CACHE PATH "Path to SDL2 2.30+ source directory")

if(NOT SDL2_SRC_DIR OR NOT EXISTS "${SDL2_SRC_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Set SDL2_DIR environment variable or -PSDL2_DIR=/path/to/SDL2-2.30.x (see android/README.md)")
endif()

set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory("${SDL2_SRC_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/sdl2")

file(GLOB PBR_GEN_SOURCES "${PBR_GEN_DIR}/part_*.c" "${PBR_GEN_DIR}/table.c")
if(NOT PBR_GEN_SOURCES)
    message(FATAL_ERROR "Generated game C files missing in ${PBR_GEN_DIR}. Run 'python3 -m recomp.gen' on PC first with your own disc.")
endif()

set(PBR_RT_SOURCES
    ${PBR_RT_DIR}/ax_aux.c
    ${PBR_RT_DIR}/ax_mixer.c
    ${PBR_RT_DIR}/boot.c
    ${PBR_RT_DIR}/fiber_asm.S
    ${PBR_RT_DIR}/fiber_posix.c
    ${PBR_RT_DIR}/gp_thread.c
    ${PBR_RT_DIR}/gx.c
    ${PBR_RT_DIR}/gx_render.c
    ${PBR_RT_DIR}/hle_audio.c
    ${PBR_RT_DIR}/hle_ds.c
    ${PBR_RT_DIR}/hle_dwc.c
    ${PBR_RT_DIR}/hle_fast.c
    ${PBR_RT_DIR}/hle_gx.c
    ${PBR_RT_DIR}/hle_input.c
    ${PBR_RT_DIR}/hle_nand.c
    ${PBR_RT_DIR}/hle_os.c
    ${PBR_RT_DIR}/hle_sys.c
    ${PBR_RT_DIR}/menu.c
    ${PBR_RT_DIR}/mods.c
    ${PBR_RT_DIR}/platform_sdl.c
    ${PBR_RT_DIR}/audio_sdl.c
    ${PBR_RT_DIR}/ppc_rt.c
    ${CMAKE_CURRENT_SOURCE_DIR}/android_bridge.c
)

add_library(main SHARED ${PBR_RT_SOURCES} ${PBR_GEN_SOURCES})
target_include_directories(main PRIVATE ${PBR_RT_DIR} ${PBR_GEN_DIR} "${SDL2_SRC_DIR}/include")
target_compile_definitions(main PRIVATE PBR_GLES=1)
target_compile_options(main PRIVATE -O2 -fno-strict-aliasing -fno-math-errno -w)
target_link_libraries(main PRIVATE SDL2 SDL2main GLESv3 EGL android log m)
