cmake_minimum_required(VERSION 3.21)

project(Bifrost
    VERSION 1.0.0
    DESCRIPTION "Win32 browser and world explorer for Ragnarok Online client data"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)

if(NOT WIN32)
    message(FATAL_ERROR "Bifrost targets the Win32 API and only builds on Windows.")
endif()

enable_language(RC)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Third-party sources
# ---------------------------------------------------------------------------
set(BIFROST_EXTERNAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../external_source"
    CACHE PATH "Directory holding the unpacked third-party source trees")
get_filename_component(BIFROST_EXTERNAL_DIR "${BIFROST_EXTERNAL_DIR}" ABSOLUTE)

set(ZLIB_DIR "${BIFROST_EXTERNAL_DIR}/zlib-1.3.2")
set(STB_DIR  "${BIFROST_EXTERNAL_DIR}/stb-master")

if(NOT EXISTS "${ZLIB_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "zlib not found at ${ZLIB_DIR}\n"
        "Point -DBIFROST_EXTERNAL_DIR=<path> at the folder containing zlib-1.3.2.")
endif()
if(NOT EXISTS "${STB_DIR}/stb_image.h")
    message(FATAL_ERROR
        "stb_image.h not found at ${STB_DIR}\n"
        "Point -DBIFROST_EXTERNAL_DIR=<path> at the folder containing stb-master.")
endif()

# Build zlib as a static library only; skip its tests, shared lib and install rules.
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_SHARED  OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_STATIC  ON  CACHE BOOL "" FORCE)
set(ZLIB_INSTALL       OFF CACHE BOOL "" FORCE)
add_subdirectory("${ZLIB_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/zlib" EXCLUDE_FROM_ALL)

# stb is header-only; one translation unit provides the implementation.
add_library(stb_image STATIC
    src/third_party/stb_image_impl.c
    src/third_party/stb_image_write_impl.c)
target_include_directories(stb_image PUBLIC "${STB_DIR}")
target_compile_definitions(stb_image PRIVATE STBI_NO_STDIO STBI_NO_LINEAR STBI_NO_HDR)
if(NOT MSVC)
    target_compile_options(stb_image PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# Bifrost
# ---------------------------------------------------------------------------
# MinGW's windres shells out to `gcc -E` without quoting its -I arguments, so any
# include path containing a space gets split and the preprocess fails. Compiling
# the .rc in its own object library keeps every include flag away from it; the
# script only needs <windows.h> and its sibling resource.h, both of which resolve
# with no -I at all.
add_library(bifrost_res OBJECT res/app.rc)

# Settings every target in the project shares.
add_library(bifrost_common INTERFACE)
target_compile_definitions(bifrost_common INTERFACE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    STRICT
    _WIN32_WINNT=0x0601)
if(MSVC)
    target_compile_options(bifrost_common INTERFACE /W4 /permissive- /utf-8)
else()
    target_compile_options(bifrost_common INTERFACE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# bifrost_format -- the archive and asset readers
# ---------------------------------------------------------------------------
# Nothing here opens a window or touches a graphics device, so both the browser
# and the world client link it, and the corpus-scanning test harnesses can link
# it on its own.
add_library(bifrost_format STATIC
    src/formats/inspect.cpp
    src/grf/grf_des.cpp
    src/grf/grf_archive.cpp
    src/model/rsm.cpp
    src/model/rsm2.cpp
    src/model/mesh.cpp
    src/model/gnd.cpp
    src/model/rsw.cpp
    src/model/map_scene.cpp
    src/sprite/sprite.cpp
    src/world/rathena.cpp
    src/util/bgm.cpp
    src/util/encoding.cpp)

target_include_directories(bifrost_format PUBLIC
    src
    "${ZLIB_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}/zlib")

target_link_libraries(bifrost_format PUBLIC bifrost_common zlibstatic stb_image)

# ---------------------------------------------------------------------------
# bifrost_render -- the Direct3D 11 viewport
# ---------------------------------------------------------------------------
add_library(bifrost_render STATIC src/render/model_view.cpp)
target_link_libraries(bifrost_render PUBLIC bifrost_format d3d11 dxgi user32 gdi32)

# ---------------------------------------------------------------------------
# Bifrost -- the archive browser
# ---------------------------------------------------------------------------
add_executable(bifrost WIN32
    src/main.cpp
    src/app_window.cpp
    src/app_window_media.cpp
    src/app_window_preview.cpp
    src/util/audio.cpp
    $<TARGET_OBJECTS:bifrost_res>)

target_include_directories(bifrost PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}")         # so "res/resource.h" resolves

target_link_libraries(bifrost PRIVATE
    bifrost_render
    comctl32
    comdlg32
    winmm
    shlwapi
    shell32
    ole32)

# ---------------------------------------------------------------------------
# Midgard -- the world explorer
# ---------------------------------------------------------------------------
add_executable(midgard WIN32 src/client/main.cpp)
target_link_libraries(midgard PRIVATE bifrost_render shlwapi shell32 winmm)

if(NOT MSVC)
    foreach(exe bifrost midgard)
        target_link_options(${exe} PRIVATE
            -municode
            -static-libgcc
            -static-libstdc++
            -static)
    endforeach()
endif()

set_target_properties(bifrost PROPERTIES OUTPUT_NAME "Bifrost")
set_target_properties(midgard PROPERTIES OUTPUT_NAME "Midgard")

install(TARGETS bifrost midgard RUNTIME DESTINATION bin)

message(STATUS "Bifrost: external sources at ${BIFROST_EXTERNAL_DIR}")
