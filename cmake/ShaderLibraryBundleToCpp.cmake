##############################################################################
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
#  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
#  either express or implied. See the license for the specific language governing permissions
#  and limitations under the license.
#
##############################################################################

# ShaderLibraryBundleToCpp.cmake
# Converts the shader library bundle into a generated C++ source holding its bytes.
# Usage: cmake -P ShaderLibraryBundleToCpp.cmake <input_bundle> <output_cpp>

cmake_minimum_required(VERSION 3.12)

set(INPUT_FILE "${CMAKE_ARGV3}")
set(OUTPUT_FILE "${CMAKE_ARGV4}")

if(NOT INPUT_FILE OR NOT OUTPUT_FILE)
    message(FATAL_ERROR "Usage: cmake -P ShaderLibraryBundleToCpp.cmake <input_bundle> <output_cpp>")
endif()

# The header names the input by basename alone: the absolute path differs per build directory,
# and the generated source must be identical wherever it is produced.
get_filename_component(INPUT_NAME "${INPUT_FILE}" NAME)

# The hex read yields the whole file as one lowercase hex string; one replacement pass turns every
# byte into a 0x.. literal. A per-byte interpreter loop would visit each byte through the CMake
# language and is quadratic on the immutable string, which is minutes of configure time for a
# bundle of a few hundred kilobytes.
file(READ "${INPUT_FILE}" BINARY_DATA HEX)
string(LENGTH "${BINARY_DATA}" HEX_LENGTH)
math(EXPR BYTE_COUNT "${HEX_LENGTH} / 2")
string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1," HEX_BYTES "${BINARY_DATA}")
# The CMake regex flavor has no counted repetition, so a sixteen-byte line spells the byte pattern
# out sixteen times inside one capture group and a single pass breaks the array into lines.
set(BYTE_PATTERN "0x[0-9a-fA-F][0-9a-fA-F],")
set(LINE_PATTERN "")
foreach(_BYTE_INDEX RANGE 1 16)
    string(APPEND LINE_PATTERN "${BYTE_PATTERN}")
endforeach()
string(REGEX REPLACE "(${LINE_PATTERN})" "\\1\n  " ARRAY_CONTENT "${HEX_BYTES}")
string(STRIP "${ARRAY_CONTENT}" ARRAY_CONTENT)
string(REGEX REPLACE ",$" "" ARRAY_CONTENT "${ARRAY_CONTENT}")

# The source lands in a temporary file first and reaches its name in one rename: a build
# interrupted mid-write leaves no half file behind, and the byte count and the array it names
# can never describe two different writes.
set(TEMPORARY_FILE "${OUTPUT_FILE}.tmp")
file(WRITE "${TEMPORARY_FILE}"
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

// The loader reads the SPIR-V modules as uint32_t words in place, so the array's base address is
// the alignment the linker depends on; the module offsets inside are already word aligned.
alignas(4) const uint8_t SHADER_LIBRARY_BUNDLE_DATA[] = {${ARRAY_CONTENT}
};

}  // namespace

const uint8_t* GetEmbeddedShaderLibraryBundle(size_t* size) {
  if (size != nullptr) {
    *size = ${BYTE_COUNT};
  }
  return SHADER_LIBRARY_BUNDLE_DATA;
}

}  // namespace tgfx
")
file(RENAME "${TEMPORARY_FILE}" "${OUTPUT_FILE}")
message(STATUS "Generated ${OUTPUT_FILE} (${BYTE_COUNT} bytes)")
