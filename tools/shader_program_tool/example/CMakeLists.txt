cmake_minimum_required(VERSION 3.13)
if (CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(TGFXGainExample LANGUAGES CXX)
endif ()

# Reuse the parent project's TGFX target or locate a prebuilt SDK.
if (NOT TARGET tgfx)
    find_path(TGFX_INCLUDE_DIR tgfx/gpu/RuntimeEffect.h HINTS "${TGFX_SDK_ROOT}/include")
    find_library(TGFX_LIBRARY NAMES tgfx tgfx.a HINTS "${TGFX_SDK_ROOT}/lib")
    if (NOT TGFX_INCLUDE_DIR OR NOT TGFX_LIBRARY)
        message(FATAL_ERROR "Set TGFX_SDK_ROOT or provide TGFX_INCLUDE_DIR and TGFX_LIBRARY")
    endif ()
    add_library(tgfx UNKNOWN IMPORTED)
    set_target_properties(tgfx PROPERTIES IMPORTED_LOCATION "${TGFX_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${TGFX_INCLUDE_DIR}")
endif ()

if (NOT COMMAND tgfx_add_shader)
    # These paths locate the CMake module. For a standalone checkout, set
    # TGFX_SHADER_PROGRAM_TOOL to the host executable or put it on PATH.
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../cmake"
            "${CMAKE_CURRENT_LIST_DIR}/../../../cmake")
    if (TGFX_HOST_TOOLS)
        set(CMAKE_MODULE_PATH "${TGFX_HOST_TOOLS}/share/shader_program_tool/cmake" ${CMAKE_MODULE_PATH})
    endif ()
    include(TgfxShader)
endif ()

add_library(GainEffect STATIC GainEffect.cpp GainEffect.h)
target_compile_features(GainEffect PUBLIC cxx_std_17)
target_include_directories(GainEffect PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(GainEffect PUBLIC tgfx)
tgfx_add_shader(GainEffect VERTEX Gain.vert FRAGMENT Gain.frag)
