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
# Compile one vertex/fragment pair on the host and add its generated C++ to target.
# The installed module lives in share/shader_program_tool/cmake below the tool prefix.
get_filename_component(_tgfx_shader_bin "${CMAKE_CURRENT_LIST_DIR}/../../../bin" ABSOLUTE)

# Including this module from a source checkout bypasses configure_file.
set(_tgfx_shader_version "@TGFX_VERSION@")
if (_tgfx_shader_version MATCHES "^@")
    get_filename_component(_tgfx_version_file "${CMAKE_CURRENT_LIST_DIR}/../CMakeLists.txt" ABSOLUTE)
    if (EXISTS "${_tgfx_version_file}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_tgfx_version_file}")
        file(STRINGS "${_tgfx_version_file}" _tgfx_version_line REGEX "^set[(]TGFX_VERSION ")
        string(REGEX MATCH "[0-9]+[.][0-9]+[.][0-9]+" _tgfx_shader_version "${_tgfx_version_line}")
    endif ()
endif ()

function(tgfx_add_shader target)
    cmake_parse_arguments(PARSE_ARGV 1 shader "" "NAME;VERTEX;FRAGMENT" "TARGETS;DEFINES;OPTIONS")
    if (NOT TARGET "${target}" OR NOT shader_VERTEX OR NOT shader_FRAGMENT
            OR shader_UNPARSED_ARGUMENTS OR shader_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "Expected tgfx_add_shader(target VERTEX file.vert FRAGMENT file.frag ...)")
    endif ()
    get_filename_component(vertex "${shader_VERTEX}" ABSOLUTE)
    get_filename_component(fragment "${shader_FRAGMENT}" ABSOLUTE)
    if (NOT DEFINED shader_NAME)
        get_filename_component(shader_NAME "${vertex}" NAME)
        string(REGEX REPLACE "[.]vert$" "" shader_NAME "${shader_NAME}")
        get_filename_component(stem "${fragment}" NAME)
        string(REGEX REPLACE "[.]frag$" "" stem "${stem}")
        if (NOT shader_NAME STREQUAL stem)
            message(FATAL_ERROR "Different shader file stems require NAME")
        endif ()
    endif ()
    if (NOT shader_NAME MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "Invalid shader program name: ${shader_NAME}")
    endif ()

    set(dependencies "")
    if (TGFX_SHADER_PROGRAM_TOOL)
        set(tool "${TGFX_SHADER_PROGRAM_TOOL}")
    elseif (TGFX_SHADER_TOOL_FROM_HOST AND TGFX_PROGRAM_TOOL_COMMAND)
        set(tool "${TGFX_PROGRAM_TOOL_COMMAND}")
        list(APPEND dependencies tgfx_host_shader_tool)
    elseif (TARGET shader_program_tool AND NOT CMAKE_CROSSCOMPILING)
        set(tool "$<TARGET_FILE:shader_program_tool>")
        list(APPEND dependencies shader_program_tool)
    else ()
        # Keep automatic discovery separate from the user's explicit override. A subsequent
        # configure can load this module from a different SDK prefix.
        find_program(_tgfx_program_tool shader_program_tool
                HINTS "${_tgfx_shader_bin}" NO_CMAKE_FIND_ROOT_PATH)
        set(tool "${_tgfx_program_tool}")
        unset(_tgfx_program_tool CACHE)
    endif ()
    if (NOT dependencies AND (NOT tool OR NOT EXISTS "${tool}"))
        message(FATAL_ERROR "Set TGFX_SHADER_PROGRAM_TOOL to the host shader_program_tool executable")
    endif ()

    # In-tree targets already build from the same sources. Check each external tool once per
    # configure, preferring an explicit SDK version over the module version.
    if (NOT dependencies)
        set(expected "${TGFX_VERSION}")
        if (NOT expected)
            set(expected "${_tgfx_shader_version}")
        endif ()
        if (NOT expected MATCHES "^[0-9]")
            message(FATAL_ERROR "Set TGFX_VERSION for the external shader_program_tool")
        endif ()
        get_property(version GLOBAL PROPERTY "_tgfx_tool_version_${tool}")
        if (NOT version)
            execute_process(COMMAND "${tool}" --version OUTPUT_VARIABLE version
                    OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
            if (NOT status EQUAL 0)
                message(FATAL_ERROR "Cannot run host tool: ${tool} --version")
            endif ()
            set_property(GLOBAL PROPERTY "_tgfx_tool_version_${tool}" "${version}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tool}")
        endif ()
        if (NOT version STREQUAL "shader_program_tool ${expected}")
            message(FATAL_ERROR "TGFX ${expected} requires shader_program_tool ${expected}, got '${version}' at ${tool}. Set TGFX_SHADER_PROGRAM_TOOL to the matching host tool.")
        endif ()
    endif ()

    set(args "")
    if (shader_TARGETS)
        list(JOIN shader_TARGETS "," targets)
        list(APPEND args --targets "${targets}")
    endif ()
    foreach (define IN LISTS shader_DEFINES)
        list(APPEND args -D "${define}")
    endforeach ()
    foreach (option IN LISTS shader_OPTIONS)
        if (option STREQUAL "--check")
            message(FATAL_ERROR "tgfx_add_shader requires C++ output. Run --check separately.")
        endif ()
        if (option MATCHES "^--(out-dir|depfile|name|targets)$")
            message(FATAL_ERROR "tgfx_add_shader manages ${option}")
        endif ()
    endforeach ()
    list(APPEND args ${shader_OPTIONS})

    set(dir "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders/${target}")
    if (CMAKE_CONFIGURATION_TYPES)
        # Xcode needs a single source reference across configurations in its project model.
        if (CMAKE_GENERATOR STREQUAL "Xcode" OR CMAKE_VERSION VERSION_LESS 3.20)
            string(APPEND dir "/${CMAKE_CFG_INTDIR}")
        else ()
            string(APPEND dir "/$<CONFIG>")
        endif ()
    endif ()
    set(output "${dir}/${shader_NAME}Shader")
    # Make compares timestamps even when the tool kept identical output bytes.
    # CMake updates secondary outputs itself. Refresh the primary output as well.
    set(refresh "")
    set(config "")
    if (CMAKE_GENERATOR MATCHES "Makefiles")
        set(config "${output}.args")
        file(GENERATE OUTPUT "${config}" CONTENT "${vertex}\n${fragment}\n${tool}\n${args}\n")
        set(refresh COMMAND "${CMAKE_COMMAND}" -E touch_nocreate "${output}.cpp")
    endif ()
    add_custom_command(OUTPUT "${output}.cpp" "${output}.h"
            COMMAND "${tool}" "${vertex}" "${fragment}" --name "${shader_NAME}"
                    --out-dir "${dir}" ${args}
            ${refresh}
            DEPENDS ${dependencies} "${tool}" "${vertex}" "${fragment}" ${config}
            VERBATIM)
    target_sources(${target} PRIVATE "${output}.cpp" "${output}.h")
    target_include_directories(${target} PRIVATE "${dir}")
endfunction()
