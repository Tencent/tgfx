# ShaderLibraryBundleToCpp.cmake
# Converts the shader library bundle into a generated C++ source holding its bytes.
# Usage: cmake -P ShaderLibraryBundleToCpp.cmake <input_bundle> <output_cpp>

cmake_minimum_required(VERSION 3.12)

set(INPUT_FILE "${CMAKE_ARGV3}")
set(OUTPUT_FILE "${CMAKE_ARGV4}")

if(NOT INPUT_FILE OR NOT OUTPUT_FILE)
    message(FATAL_ERROR "Usage: cmake -P ShaderLibraryBundleToCpp.cmake <input_bundle> <output_cpp>")
endif()

file(SIZE "${INPUT_FILE}" BYTE_COUNT)
# The header names the input by basename alone: the absolute path differs per build directory,
# and the generated source must be identical wherever it is produced.
get_filename_component(INPUT_NAME "${INPUT_FILE}" NAME)

set(ARRAY_CONTENT "")
file(READ "${INPUT_FILE}" BINARY_DATA HEX)
string(LENGTH "${BINARY_DATA}" HEX_LENGTH)
math(EXPR LAST_INDEX "${HEX_LENGTH} - 1")
set(LINE "")
set(COL 0)
foreach(INDEX RANGE 0 ${LAST_INDEX} 2)
    string(SUBSTRING "${BINARY_DATA}" ${INDEX} 2 BYTE)
    if(COL GREATER 0)
        string(APPEND LINE ",")
    endif()
    string(APPEND LINE "0x${BYTE}")
    math(EXPR COL "${COL} + 1")
    if(COL EQUAL 16)
        string(APPEND ARRAY_CONTENT "\n  ${LINE},")
        set(LINE "")
        set(COL 0)
    endif()
endforeach()
if(COL GREATER 0)
    string(APPEND ARRAY_CONTENT "\n  ${LINE}")
endif()

file(WRITE "${OUTPUT_FILE}"
"///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the \"License\"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an \"AS IS\" BASIS, WITHOUT WARRANTIES OF ANY KIND, either express
//  or implied. see the license for the specific language governing permissions and limitations
//  under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////
// Auto-generated from ${INPUT_NAME}; do not edit.
#include <cstddef>
#include <cstdint>

namespace tgfx {

namespace {

const uint8_t kShaderLibraryBundleData[] = {${ARRAY_CONTENT}
};

}  // namespace

const uint8_t* GetEmbeddedShaderLibraryBundle(size_t* size) {
  if (size != nullptr) {
    *size = ${BYTE_COUNT};
  }
  return kShaderLibraryBundleData;
}

}  // namespace tgfx
")
message(STATUS "Generated ${OUTPUT_FILE} (${BYTE_COUNT} bytes)")
