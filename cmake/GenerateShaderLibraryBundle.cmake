# Runs shader_library_tool as one build step and publishes a completion stamp only after every
# generated output exists. Invalidate the old stamp before starting the writer.
#
# Usage:
#   cmake -DTOOL=<tool> -DSHADER_DIR=<dir> -DBUNDLE=<bundle> -DLANGUAGES=<list>
#         -DCOMPRESSION=<none|zlib> -DSTAMP=<stamp> -DEXPECTED_OUTPUTS=<a|b|c>
#         [-DCONFIG_FILE=<file>] [-DCHECK_INPUTS=<file>]
#         -P GenerateShaderLibraryBundle.cmake
#
# CONFIG_FILE is optional: the build passes the file that records the configuration, so a change to
# it re-runs this step through the stamp rule's dependencies. The applied configuration is compared
# either way.

cmake_minimum_required(VERSION 3.12)

foreach(REQUIRED_VARIABLE TOOL SHADER_DIR BUNDLE LANGUAGES COMPRESSION STAMP EXPECTED_OUTPUTS)
    if(NOT DEFINED ${REQUIRED_VARIABLE} OR "${${REQUIRED_VARIABLE}}" STREQUAL "")
        message(FATAL_ERROR "GenerateShaderLibraryBundle.cmake requires -D${REQUIRED_VARIABLE}=...")
    endif()
endforeach()

string(REPLACE "|" ";" EXPECTED_OUTPUT_LIST "${EXPECTED_OUTPUTS}")

# The configuration the last generation used, published beside the stamp. A language, compression or
# strictness change rewrites the bundle without touching any input, and a reconfigure that changes
# one of them can land within the same second as the stamp, so the mtime checks alone cannot see it.
set(CONFIG_SIGNATURE "LANGUAGES=${LANGUAGES}|COMPRESSION=${COMPRESSION}|STRICT=${STRICT}")
set(APPLIED_CONFIG "${STAMP}.config")

if(CHECK_INPUTS)
    # Some Make versions compare mtimes at whole-second resolution. Recheck the
    # stamp with CMake's file times before accepting a no-op build.
    file(STRINGS "${CHECK_INPUTS}" INPUTS)
    list(APPEND INPUTS "${CHECK_INPUTS}" "${TOOL}" "${CMAKE_CURRENT_LIST_FILE}")
    if(DEFINED CONFIG_FILE AND EXISTS "${CONFIG_FILE}")
        list(APPEND INPUTS "${CONFIG_FILE}")
    endif()
    set(COMPLETE TRUE)
    foreach(INPUT IN LISTS INPUTS)
        if("${INPUT}" IS_NEWER_THAN "${STAMP}")
            set(COMPLETE FALSE)
            break()
        endif()
    endforeach()
    foreach(OUTPUT IN LISTS EXPECTED_OUTPUT_LIST)
        if(NOT EXISTS "${OUTPUT}")
            set(COMPLETE FALSE)
            break()
        endif()
    endforeach()
    if(COMPLETE)
        set(APPLIED_SIGNATURE "")
        if(EXISTS "${APPLIED_CONFIG}")
            file(READ "${APPLIED_CONFIG}" APPLIED_SIGNATURE)
        endif()
        if(NOT "${APPLIED_SIGNATURE}" STREQUAL "${CONFIG_SIGNATURE}")
            set(COMPLETE FALSE)
        endif()
    endif()
    if(COMPLETE)
        return()
    endif()
endif()

file(REMOVE "${STAMP}")
if(STRICT)
    set(VALIDATION_OPTION --strict)
endif()
execute_process(
        COMMAND "${TOOL}" ${VALIDATION_OPTION}
                --shader-dir "${SHADER_DIR}"
                --library-bundle "${BUNDLE}"
                --library-languages "${LANGUAGES}"
                --library-compression "${COMPRESSION}"
        RESULT_VARIABLE TOOL_RESULT
        OUTPUT_VARIABLE TOOL_STDOUT
        ERROR_VARIABLE TOOL_STDERR)

if("${TOOL_RESULT}" STREQUAL "0" AND NOT "${TOOL_STDERR}" STREQUAL "")
    message(STATUS "${TOOL_STDERR}")
endif()
if(NOT "${TOOL_RESULT}" STREQUAL "0")
    if(NOT "${TOOL_STDOUT}" STREQUAL "")
        message(STATUS "${TOOL_STDOUT}")
    endif()
    if(NOT "${TOOL_STDERR}" STREQUAL "")
        message(STATUS "${TOOL_STDERR}")
    endif()
    message(FATAL_ERROR
            "Shader library bundle generation failed (shader_library_tool exit '${TOOL_RESULT}'). "
            "The build is stopped and no completion stamp was published.")
endif()

foreach(EXPECTED_OUTPUT IN LISTS EXPECTED_OUTPUT_LIST)
    if(NOT EXISTS "${EXPECTED_OUTPUT}")
        message(FATAL_ERROR
                "Shader library bundle generation reported success but did not write "
                "'${EXPECTED_OUTPUT}'. The build is stopped and no completion stamp was published.")
    endif()
endforeach()

file(SIZE "${BUNDLE}" BUNDLE_SIZE)
if(BUNDLE_SIZE EQUAL 0)
    message(FATAL_ERROR
            "Shader library bundle generation wrote an empty bundle. The build is stopped and no "
            "completion stamp was published.")
endif()

file(WRITE "${APPLIED_CONFIG}" "${CONFIG_SIGNATURE}")
file(TOUCH "${STAMP}")
message(STATUS
        "Shader library bundle generation completed (${LANGUAGES}, ${COMPRESSION}, "
        "${BUNDLE_SIZE} bytes).")
