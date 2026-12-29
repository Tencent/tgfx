################################################/
#
#  Tencent is pleased to support the open source community by making tgfx available.
#
#  Copyright (C) 2026 Tencent. All rights reserved.
#
#  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
#  in compliance with the License. You may obtain a copy of the License at
#
#      https://opensource.org/licenses/BSD-3-Clause
#
#  unless required by applicable law or agreed to in writing, software distributed under the
#  license is distributed on an "as is" basis, without warranties or conditions of any kind,
#  either express or implied. see the license for the specific language governing permissions
#  and limitations under the license.
#
################################################/
# Host-only compilation primitives used by both shader tools.
include("${TGFX_SOURCE_DIR}/third_party/vendor_tools/vendor.cmake")
include("${TGFX_SOURCE_DIR}/cmake/TgfxShaderc.cmake")
include("${TGFX_SOURCE_DIR}/cmake/TgfxTint.cmake")
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    tgfx_sync_shaderc_deps()
endif ()

# A host without vendored shaderc/SPIRV-Cross can still build the tool when no translated section is
# needed. Otherwise the configure stops with an explanation: every build generates its own bundle,
# there is no published-bundle fallback. The check runs automatically against the host platform
# vendor.json covers, so the stop happens at configure time instead of mid-build.
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR AND
        NOT CMAKE_HOST_SYSTEM_NAME MATCHES "Darwin|Windows|Linux")
    message(FATAL_ERROR
            "The shader compiler cannot be built on "
            "the host (${CMAKE_HOST_SYSTEM_NAME}): vendor.json vendors shaderc and SPIRV-Cross for "
            "mac, win and linux hosts only, and the tool runs on the build host alone. Build from "
            "one of those hosts, or keep TGFX_SHADER_LIBRARY_LANGUAGES at \"glsl\".")
endif ()

# The include root exposed to the tool is `src` — every shared header spells its path as gpu/... or
# core/utils/..., and an include path is a directory root, so the per-header boundary (contract layer
# plus declaration layer only) is what ShaderLibraryToolTest's LayeringTest enforces, not this list.
# The runtime's public API root (`include`, the tgfx/... headers) is deliberately not exposed: the
# tool has no business with it.
#
# Only these compiler primitives are shared. Operator slicing, bundle generation and the
# console interface remain private to shader_library_tool_core.
set(SHARED_COMPILER_FILES)
foreach (name GlslCompiler HlslTranslator MslTranslator SamplerLayoutRewrite StageCompiler WgslTranslator)
    list(APPEND SHARED_COMPILER_FILES "${TGFX_SOURCE_DIR}/tools/shader_library_tool/compile/${name}.cpp")
endforeach ()
# Only host adapters that call SPIRV-Cross may catch its exceptions. Source options
# follow inherited target flags so the runtime can still build with exceptions disabled.
function(tgfx_spirv_cross_adapter)
    if (MSVC)
        set(option /EHsc)
    else ()
        set(option -fexceptions)
    endif ()
    set_property(SOURCE ${ARGN} APPEND PROPERTY COMPILE_OPTIONS ${option})
endfunction()

tgfx_spirv_cross_adapter(
        "${TGFX_SOURCE_DIR}/tools/shader_library_tool/compile/HlslTranslator.cpp"
        "${TGFX_SOURCE_DIR}/tools/shader_library_tool/compile/MslTranslator.cpp")
add_library(tgfx_shader_compiler STATIC ${SHARED_COMPILER_FILES})
target_include_directories(tgfx_shader_compiler PUBLIC "${TGFX_SOURCE_DIR}/src" "${TGFX_SOURCE_DIR}/tools/shader_library_tool")
target_include_directories(tgfx_shader_compiler SYSTEM PUBLIC
        "${TGFX_SOURCE_DIR}/third_party/shaderc/libshaderc/include"
        "${TGFX_SOURCE_DIR}/third_party/SPIRV-Cross")
target_compile_options(tgfx_shader_compiler PRIVATE ${TGFX_COMPILE_OPTIONS})
if (WIN32)
    target_compile_definitions(tgfx_shader_compiler PUBLIC NOMINMAX _USE_MATH_DEFINES)
endif ()

# Keep build-time compiler dependencies isolated from the runtime tgfx archive. The translator and
# the optional bundle compressor are independent: a raw GLSL bundle needs neither, while a zlib
# container may be built without any translator.
set(SHADER_TOOL_STATIC_VENDORS)
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    list(APPEND SHADER_TOOL_STATIC_VENDORS shaderc SPIRV-Cross)
endif ()
if (TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "zlib")
    list(APPEND SHADER_TOOL_STATIC_VENDORS zlib)
elseif (NOT TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "none")
    message(FATAL_ERROR
            "TGFX_SHADER_BUNDLE_COMPRESSION must be 'none' or 'zlib', got "
            "'${TGFX_SHADER_BUNDLE_COMPRESSION}'.")
endif ()
if (SHADER_TOOL_STATIC_VENDORS)
    add_vendor_target(shader-tool-vendor STATIC_VENDORS ${SHADER_TOOL_STATIC_VENDORS}
            CONFIG_DIR "${TGFX_SOURCE_DIR}")
    add_dependencies(tgfx_shader_compiler shader-tool-vendor)
    find_vendor_libraries(shader-tool-vendor STATIC SHADER_TOOL_VENDOR_LIBS)
    target_link_libraries(tgfx_shader_compiler PUBLIC ${SHADER_TOOL_VENDOR_LIBS})
endif ()
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    # Defined exactly when the translation layer is linked; the compile primitives turn the
    # translation entry points into loud failures otherwise.
    target_compile_definitions(tgfx_shader_compiler PUBLIC TGFX_SHADER_TOOL_HAS_TRANSLATOR=1)
endif ()

if (TGFX_BUILD_SHADER_PROGRAM_TOOL OR TGFX_SHADER_LIBRARY_LANGUAGES MATCHES "wgsl")
    tgfx_setup_tint()
    # Tint is used by the shader tool's compile layer, never by the runtime archive.
    target_include_directories(tgfx_shader_compiler SYSTEM PRIVATE
            "${TGFX_SOURCE_DIR}/third_party/tint" "${TGFX_SOURCE_DIR}/third_party/tint/include")
    target_link_libraries(tgfx_shader_compiler PUBLIC libtint)
    # The program CLI exposes the same set of targets as the linked host compiler.
    target_compile_definitions(tgfx_shader_compiler PUBLIC TGFX_SHADER_TOOL_HAS_TINT=1)
endif ()

if (NOT DEFINED TGFX_VERSION)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TGFX_SOURCE_DIR}/CMakeLists.txt")
    file(STRINGS "${TGFX_SOURCE_DIR}/CMakeLists.txt" version_line REGEX "^set\\(TGFX_VERSION ")
    string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" TGFX_VERSION "${version_line}")
endif ()
