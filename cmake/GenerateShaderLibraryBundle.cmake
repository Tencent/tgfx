# Runs shader_library_tool as one build step and publishes a completion stamp only after every
# generated output exists. Invalidate the old stamp before starting the writer.
#
# Usage:
#   cmake -DTOOL=<tool> -DSHADER_DIR=<dir> -DBUNDLE=<bundle> -DLANGUAGES=<list>
#         -DCOMPRESSION=<none|zlib> -DSTAMP=<stamp> -DEXPECTED_OUTPUTS=<a|b|c>
#         -P GenerateShaderLibraryBundle.cmake

cmake_minimum_required(VERSION 3.12)

foreach(REQUIRED_VARIABLE TOOL SHADER_DIR BUNDLE LANGUAGES COMPRESSION STAMP EXPECTED_OUTPUTS)
    if(NOT DEFINED ${REQUIRED_VARIABLE} OR "${${REQUIRED_VARIABLE}}" STREQUAL "")
        message(FATAL_ERROR "GenerateShaderLibraryBundle.cmake requires -D${REQUIRED_VARIABLE}=...")
    endif()
endforeach()

string(REPLACE "|" ";" EXPECTED_OUTPUT_LIST "${EXPECTED_OUTPUTS}")

if(CHECK_INPUTS)
    # Some Make versions compare mtimes at whole-second resolution. Recheck the
    # stamp with CMake's file times before accepting a no-op build.
    file(STRINGS "${CHECK_INPUTS}" INPUTS)
    list(APPEND INPUTS "${CHECK_INPUTS}" "${TOOL}" "${CMAKE_CURRENT_LIST_FILE}")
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

file(TOUCH "${STAMP}")
message(STATUS
        "Shader library bundle generation completed (${LANGUAGES}, ${COMPRESSION}, "
        "${BUNDLE_SIZE} bytes).")
