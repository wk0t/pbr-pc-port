cmake_minimum_required(VERSION 3.16)
project(pbr_recomp LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(PBR_GEN_DIR "${CMAKE_SOURCE_DIR}/build/recomp/gen" CACHE PATH "Generated PowerPC-to-C directory")
set(PBR_RT_DIR  "${CMAKE_SOURCE_DIR}/recomp/runtime")

set(PBR_COMMON_RT
    ${PBR_RT_DIR}/ax_aux.c
    ${PBR_RT_DIR}/ax_mixer.c
    ${PBR_RT_DIR}/boot.c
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
    ${PBR_RT_DIR}/ppc_rt.c
)

if(WIN32)
    list(APPEND PBR_COMMON_RT ${PBR_RT_DIR}/platform.c ${PBR_RT_DIR}/audio_out.c)
else()
    list(APPEND PBR_COMMON_RT ${PBR_RT_DIR}/platform_sdl.c ${PBR_RT_DIR}/audio_sdl.c ${PBR_RT_DIR}/fiber_posix.c ${PBR_RT_DIR}/fiber_asm.S)
endif()

option(PBR_RUNTIME_ONLY "Build runtime object library without generated game C files (CI syntax check)" OFF)

if(PBR_RUNTIME_ONLY)
    add_library(pbr_runtime OBJECT ${PBR_COMMON_RT})
    target_include_directories(pbr_runtime PUBLIC ${PBR_RT_DIR})
    if(NOT WIN32)
        find_package(SDL2 REQUIRED)
        target_include_directories(pbr_runtime PUBLIC ${SDL2_INCLUDE_DIRS})
    endif()
    target_compile_options(pbr_runtime PRIVATE -O2 -fno-strict-aliasing -fno-math-errno -Wall -Wextra -Wno-unused-parameter)
else()
    file(GLOB PBR_GEN_SOURCES "${PBR_GEN_DIR}/part_*.c" "${PBR_GEN_DIR}/table.c")
    if(NOT PBR_GEN_SOURCES)
        message(FATAL_ERROR "Generated C sources not found in ${PBR_GEN_DIR}. Run 'python3 -m recomp.gen' with your own RPBP01 disc first.")
    endif()
    add_executable(pbr_recomp ${PBR_COMMON_RT} ${PBR_GEN_SOURCES})
    target_include_directories(pbr_recomp PRIVATE ${PBR_RT_DIR} ${PBR_GEN_DIR})
    target_compile_options(pbr_recomp PRIVATE -O2 -fno-strict-aliasing -fno-math-errno -fomit-frame-pointer -w)

    if(WIN32)
        target_link_libraries(pbr_recomp PRIVATE m winmm opengl32 gdi32 user32 shell32 windowscodecs ole32 uuid dxguid dinput8 ws2_32)
    elseif(APPLE)
        find_package(SDL2 REQUIRED)
        target_include_directories(pbr_recomp PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(pbr_recomp PRIVATE ${SDL2_LIBRARIES} "-framework OpenGL" pthread m)
    else()
        find_package(SDL2 REQUIRED)
        find_package(OpenGL REQUIRED)
        target_include_directories(pbr_recomp PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(pbr_recomp PRIVATE ${SDL2_LIBRARIES} OpenGL::GL pthread dl m)
    endif()
endif()
