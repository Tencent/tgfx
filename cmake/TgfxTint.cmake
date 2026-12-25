################################################/
#
#  Tencent is pleased to support the open source community by making tgfx available.
#
#  Copyright (C) 2026 Tencent. All rights reserved.
#
#  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
#  in compliance with the License. You may obtain a copy of the License at
#
#      https:#opensource.org/licenses/BSD-3-Clause
#
#  unless required by applicable law or agreed to in writing, software distributed under the
#  license is distributed on an "as is" basis, without warranties or conditions of any kind,
#  either express or implied. see the license for the specific language governing permissions
#  and limitations under the license.
#
################################################/
# Tint: SPIR-V to WGSL shader conversion for WebGPU. Shared by the WebGPU runtime backend and the
# shader_library_tool WebGPU bundle generation; kept in one function so the two consumers cannot
# drift apart. SPIRV-Tools/Headers come from the shaderc checkout, so shaderc sub-dependencies must
# be synced (tgfx_sync_shaderc_deps) before calling this.
#
# Requires TGFX_SOURCE_DIR to point at the tgfx source root.
function(tgfx_setup_tint)
    if (TARGET libtint)
        return()
    endif ()
    set(TINT_BUILD_CMD_TOOLS OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_AS_OTHER_OS ON CACHE BOOL "" FORCE)
    set(TINT_BUILD_SPV_READER ON CACHE BOOL "" FORCE)
    set(TINT_BUILD_WGSL_WRITER ON CACHE BOOL "" FORCE)
    set(TINT_BUILD_WGSL_READER OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_SPV_WRITER OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_MSL_WRITER OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_HLSL_WRITER OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_GLSL_WRITER OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_GLSL_VALIDATOR OFF CACHE BOOL "" FORCE)
    set(TINT_BUILD_IR ON CACHE BOOL "" FORCE)
    set(TINT_SPIRV_TOOLS_DIR "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-tools" CACHE STRING "" FORCE)
    set(TINT_SPIRV_HEADERS_DIR "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-headers" CACHE STRING "" FORCE)
    if (NOT EXISTS "${TGFX_SOURCE_DIR}/third_party/tint/CMakeLists.txt" OR
        NOT EXISTS "${TGFX_SOURCE_DIR}/third_party/tint/third_party/abseil-cpp/CMakeLists.txt")
        message(FATAL_ERROR
                "Tint is required for the WGSL shader section, but third_party/tint (or its "
                "abseil-cpp checkout) is missing. Run depsync to populate DEPS, or drop wgsl from "
                "TGFX_SHADER_LIBRARY_LANGUAGES; vendor.json carries no prebuilt tint.")
    endif ()
    add_subdirectory("${TGFX_SOURCE_DIR}/third_party/tint" "${CMAKE_CURRENT_BINARY_DIR}/tint" EXCLUDE_FROM_ALL)
endfunction()
