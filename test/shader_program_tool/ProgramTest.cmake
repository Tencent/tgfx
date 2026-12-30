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
cmake_minimum_required(VERSION 3.10)
set(work "${CMAKE_CURRENT_BINARY_DIR}/cli")
file(MAKE_DIRECTORY "${work}")
function(run expected)
    execute_process(COMMAND "${TOOL}" ${ARGN} WORKING_DIRECTORY "${work}"
            RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if (NOT "${status}" STREQUAL "${expected}")
        message(FATAL_ERROR "shader_program_tool ${ARGN} returned ${status}\n${out}${err}")
    endif ()
    set(tool_error "${err}" PARENT_SCOPE)
endfunction()

function(require file text)
    file(READ "${work}/${file}" content)
    string(FIND "${content}" "${text}" pos)
    if (pos EQUAL -1)
        message(FATAL_ERROR "${file} is missing ${text}")
    endif ()
endfunction()

file(READ "${CMAKE_CURRENT_LIST_DIR}/Common.vert" vertex)
file(READ "${CMAKE_CURRENT_LIST_DIR}/Mix.frag" fragment)
file(WRITE "${work}/Mix.vert" "// header\n#version 300 es\n${vertex}")
file(WRITE "${work}/Mix.frag" "${fragment}")
execute_process(COMMAND "${TOOL}" --version OUTPUT_VARIABLE version
        OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
if (NOT status EQUAL 0 OR NOT version STREQUAL "shader_program_tool ${SDK_VERSION}")
    message(FATAL_ERROR "Expected the TGFX SDK version ${SDK_VERSION}, got '${version}'")
endif ()
# Evaluate source macros before translating to the common SPIR-V dialect.
file(WRITE "${work}/Profile.vert" [=[
/* header */
#version 300 es
#if !defined(GL_ES) || __VERSION__ != 300 || __LINE__ != 3 || GAIN != 2
#error wrong ES profile or source line
#endif
void main() { gl_Position = vec4(1.0); }
]=])
file(WRITE "${work}/Profile.frag" [=[
#version 330 core
#if defined(GL_ES) || __VERSION__ != 330 || GAIN != 2
#error wrong desktop profile
#endif
out vec4 color;
void main() { color = vec4(1.0); }
]=])
run(0 Profile.vert Profile.frag --targets gles -D GAIN=2 --check)
run(1 Profile.vert Profile.frag --targets gles -D GAIN=3 --check)
file(WRITE "${work}/Profile.frag" [=[
#if defined(GL_ES) || __VERSION__ != 450
#error wrong default profile
#endif
out vec4 color;
void main() { color = vec4(1.0); }
]=])
run(0 Profile.vert Profile.frag --targets glsl -D GAIN=2)

# GL needs per-plane enable state for active clip distances. An unused gl_PerVertex is fine.
file(WRITE "${work}/Clip.vert" [=[
in vec2 position;
void main() {
    gl_Position = vec4(position, 0.0, 1.0);
    gl_ClipDistance[0] = position.x;
    gl_ClipDistance[2] = position.y;
}
]=])
file(WRITE "${work}/Clip.frag" "out vec4 color; void main() { color = vec4(1.0); }")
foreach (target glsl gles)
    run(1 Clip.vert Clip.frag --targets ${target} --check)
    if (NOT tool_error MATCHES "${target}.*vertex.*gl_ClipDistance")
        message(FATAL_ERROR "Expected a target-specific clip distance error, got ${tool_error}")
    endif ()
    run(1 Clip.vert Clip.frag --targets metal,${target})
endforeach ()
run(0 Clip.vert Clip.frag --targets metal --check)

file(WRITE "${work}/Early.vert" "void main() { gl_Position = vec4(1.0); }")
set(discard_shader "out vec4 color; void main() { if (gl_FragCoord.x > 0.0) discard; color = vec4(1.0); }")
file(WRITE "${work}/Early.frag" "layout(early_fragment_tests) in;\n${discard_shader}")
foreach (target gles webgpu)
    run(1 Early.vert Early.frag --targets ${target} --check)
    if (NOT tool_error MATCHES "${target}.*fragment.*EarlyFragmentTests")
        message(FATAL_ERROR "Expected an early fragment tests error, got ${tool_error}")
    endif ()
    run(1 Early.vert Early.frag --targets metal,${target})
endforeach ()
run(0 Early.vert Early.frag --targets glsl,metal,d3d12,vulkan --dump-dir early)
require(early/Early.frag.glsl "early_fragment_tests")
require(early/Early.frag.metal "early_fragment_tests")
require(early/Early.frag.hlsl "earlydepthstencil")
file(WRITE "${work}/Early.frag" "${discard_shader}")
run(0 Early.vert Early.frag --targets gles,webgpu --check)

# HLSL wrapper symbols must not shadow user attributes or textures.
run(0 Mix.vert Mix.frag --name Wrapper --targets d3d12 -D position=stage_input -D sourceImage=frag_main)
require(WrapperShader.h "unsigned frag_main = 0")
require(WrapperShader.cpp "tgfxResource")
file(READ "${work}/WrapperShader.cpp" wrapper)
if (wrapper MATCHES "stage_input = stage_input[.]" OR wrapper MATCHES "frag_main : register")
    message(FATAL_ERROR "HLSL wrapper symbols collide with shader resources")
endif ()

file(WRITE "${work}/Private.frag" [=[
in vec2 uv;
in vec4 colors[2];
out vec4 color;
float frag_main;
float SPIRV_Cross_Input(float x) { return x + 1.0; }
void main() {
    frag_main = SPIRV_Cross_Input(gl_FragCoord.x);
    color = colors[0] + colors[1] * (uv.x + frag_main);
}
]=])
run(0 Mix.vert Private.frag --name Private --targets d3d12)
file(READ "${work}/PrivateShader.cpp" privateShader)
if (privateShader MATCHES "float frag_main" OR privateShader MATCHES "float SPIRV_Cross_Input")
    message(FATAL_ERROR "HLSL private symbols collide with the entry point wrapper")
endif ()

run(0 Mix.vert Mix.frag --targets metal --name MetalCollision -D extraImage=sourceImageSmplr)
require(MetalCollisionShader.cpp "sampler sourceImageSmplr0")

file(WRITE "${work}/Instance.vert" "in vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }")
file(WRITE "${work}/Instance.frag" [=[
uniform sampler2D sourceImage;
layout(std140) uniform FilterParams { float amount; } sourceImageSmplr;
layout(std140) uniform TintParams { vec4 tint; } sourceImageSmplr0;
out vec4 color;
void main() {
    color = texture(sourceImage, vec2(0.5)) * sourceImageSmplr.amount * sourceImageSmplr0.tint;
}
]=])
run(0 Instance.vert Instance.frag --targets metal)
require(InstanceShader.cpp "sampler sourceImageSmplr00")
require(InstanceShader.cpp "sourceImage.sample(sourceImageSmplr00,")

string(REPLACE "extraImage" "sourceImage_Sampler" collision "${fragment}")
file(WRITE "${work}/Collision.frag" "${collision}")
run(0 Mix.vert Collision.frag --targets webgpu --name Collision)

string(REPLACE "exp2(exposure)" "float(textureQueryLevels(sourceImage))" query "${fragment}")
file(WRITE "${work}/Query.frag" "${query}")
run(0 Mix.vert Query.frag --targets webgpu --name Query)
require(QueryShader.cpp "textureNumLevels(")

file(WRITE "${work}/Overlap.frag" [=[
in vec2 uv;
in vec4 colors[2];
uniform sampler2D imageA;
out vec4 color;
vec4 fetchRGBA(sampler2D tex, vec2 uv) { return texture(tex, uv); }
vec4 fetchRGBA(sampler2D tex, vec3 uv) { return texture(tex, uv.xy) * uv.z; }
vec4 fetchRGBA(const vec3 value, vec3 factor) { return vec4(value * factor, 1.0); }
vec4 shade(vec3 tex, vec3 factor) { return fetchRGBA(tex, factor); }
vec4 prefetchRGBA(sampler2D tex, vec2 uv) { return texture(tex, uv) * 0.5; }
void main() {
  color = fetchRGBA(imageA, uv) * colors[0] + prefetchRGBA(imageA, uv) * colors[1];
  color += fetchRGBA(imageA, vec3(uv, 0.25));
  color += shade(colors[0].rgb, colors[1].rgb);
}
]=])
run(0 Mix.vert Overlap.frag --targets webgpu --name Overlap)

run(0 Mix.vert Overlap.frag --targets metal --name MaskCollision
    -D imageA=tgfxSampleMask -D prefetchRGBA=tgfxUserMain)

run(0 --help)
file(REMOVE_RECURSE "${work}/stages")
foreach (pass RANGE 1 2)
    run(0 Mix.vert Mix.frag --name Preview --check --targets webgpu,vulkan --dump-dir stages)
endforeach ()
require(stages/Preview.vert.wgsl "@vertex")
require(stages/Preview.frag.wgsl "@fragment")
file(READ "${work}/stages/Preview.frag.spv" magic LIMIT 4 HEX)
if (NOT magic STREQUAL "03022307" OR EXISTS "${work}/PreviewShader.h" OR
        EXISTS "${work}/stages/Preview.vert.glsl")
    message(FATAL_ERROR "Unexpected shader dump")
endif ()
file(WRITE "${work}/stages/Preview.vert.wgsl" "handwritten")
run(1 Mix.vert Mix.frag --name Preview --check --targets webgpu --dump-dir stages)
require(stages/Preview.vert.wgsl "handwritten")

run(0 Mix.vert Mix.frag --check --out-dir check-only)
run(2 Mix.vert Mix.frag --check --depfile check-only/mix.d)
run(1 Mix.vert Mix.frag --check --targets vulkan -D exposure=UINT32_MAX)
if (EXISTS "${work}/check-only")
    message(FATAL_ERROR "Check created an output directory")
endif ()

# A build rule must always produce the C++ files it declares.
file(WRITE "${work}/CMakeLists.txt" "
cmake_minimum_required(VERSION 3.10)
project(CheckOnly NONE)
include(\"${CMAKE_CURRENT_LIST_DIR}/../../cmake/TgfxShader.cmake\")
add_library(effect STATIC Mix.vert Mix.frag)
tgfx_add_shader(effect VERTEX Mix.vert FRAGMENT Mix.frag OPTIONS --check)
")
file(MAKE_DIRECTORY "${work}/build")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DTGFX_SHADER_PROGRAM_TOOL=${TOOL}" "-DTGFX_VERSION=${SDK_VERSION}" ..
        WORKING_DIRECTORY "${work}/build" RESULT_VARIABLE status ERROR_VARIABLE err)
if (status EQUAL 0 OR NOT err MATCHES "tgfx_add_shader.*--check")
    message(FATAL_ERROR "Expected tgfx_add_shader to reject --check, got ${err}")
endif ()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DTGFX_SHADER_PROGRAM_TOOL=${TOOL}" -DTGFX_VERSION=0.0.0 ..
        WORKING_DIRECTORY "${work}/build" RESULT_VARIABLE status ERROR_VARIABLE err)
if (status EQUAL 0 OR NOT err MATCHES "requires shader_program_tool 0.0.0")
    message(FATAL_ERROR "Expected a host tool version mismatch, got ${err}")
endif ()

# Reproduce a source checkout whose version differs from the external executable.
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../../cmake/TgfxShader.cmake" DESTINATION "${work}/sdk/cmake")
file(WRITE "${work}/sdk/CMakeLists.txt" "set(TGFX_VERSION 0.0.0)\n")
file(WRITE "${work}/CMakeLists.txt" "
cmake_minimum_required(VERSION 3.10)
project(SourceVersion NONE)
include(sdk/cmake/TgfxShader.cmake)
add_library(effect STATIC Mix.vert Mix.frag)
tgfx_add_shader(effect VERTEX Mix.vert FRAGMENT Mix.frag)
")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DTGFX_SHADER_PROGRAM_TOOL=${TOOL}" -UTGFX_VERSION ..
        WORKING_DIRECTORY "${work}/build" RESULT_VARIABLE status ERROR_VARIABLE err)
if (status EQUAL 0 OR NOT err MATCHES "requires shader_program_tool 0.0.0")
    message(FATAL_ERROR "Expected the source SDK version to be checked, got ${err}")
endif ()

# A fragment-only block must not force a stage-local rename of a shared varying.
run(0 Mix.vert Mix.frag --name Linked --targets glsl,gles -D uv=tgfxBlock_Params)
require(LinkedShader.cpp "tgfxBlock0_Params")
file(READ "${work}/LinkedShader.cpp" linked)
if (linked MATCHES "tgfxBlock_Params_1")
    message(FATAL_ERROR "The varying was renamed in one stage")
endif ()

# Generated headers must remain usable by C++20 consumers even when the tool builds as C++17.
foreach(keyword char8_t concept consteval constinit co_await co_return co_yield requires)
    run(1 Mix.vert Mix.frag --targets vulkan --check -D exposure=${keyword})
endforeach()
run(0 Mix.vert Mix.frag --targets vulkan --check -D exposure=requiresGain)

# These compile as GLSL but would expand as macros in the generated C++ header.
run(1 Mix.vert Mix.frag --targets vulkan -D exposure=UINT32_MAX)
run(1 Mix.vert Mix.frag --targets vulkan -D Light=INT_FAST16_MIN)
run(1 Mix.vert Mix.frag --targets vulkan -D extraImage=SIZE_MAX)
run(1 Mix.vert Mix.frag --targets vulkan -D exposure=MAXFLOAT)
if (NOT tool_error MATCHES "Params[.]MAXFLOAT")
    message(FATAL_ERROR "Missing field path in macro diagnostic: ${tool_error}")
endif ()
foreach(macro MAXFLOAT FP_NORMAL HUGE_VALL M_PI_2 M_LN2 SHRT_MAX USHRT_MAX FLT_EPSILON DBL_MAX_10_EXP
        LDBL_MIN_EXP EOF BUFSIZ DOMAIN SEEK_SET OVERFLOW TIME_UTC RAND_MAX HUGE errno SEEK_CUR SEEK_END
        FILENAME_MAX EXIT_SUCCESS small interface)
    run(1 Mix.vert Mix.frag --targets vulkan --check -D exposure=${macro})
endforeach()
run(0 Mix.vert Mix.frag --targets vulkan --check -D exposure=FP_NORMAL_GAIN)
run(0 Mix.vert Mix.frag --targets vulkan --check -D exposure=EOFValue)
run(0 Mix.vert Mix.frag --targets vulkan --name Similar -D exposure=UINT32_MAX_GAIN)
file(WRITE "${work}/Packed.frag" [=[
#extension GL_EXT_scalar_block_layout : require
precision highp float;
out vec4 fragColor;
struct Inner { float a; };
layout(std430) uniform Params { Inner data[2]; };
void main() { fragColor = vec4(data[0].a); }
]=])
run(1 Mix.vert Packed.frag --name Packed --targets vulkan --check)
run(2 Mix.vert)
run(2 Mix.vert Mix.frag --name ../Escape)
run(2 Mix.vert Mix.frag --targets invalid)
run(2 Mix.vert Mix.frag --metallib macosx)
# Regenerating a preview program must update both banners, leaving application code alone.
file(WRITE "${work}/MixShader.h" "// Generated by tgfx-shader 0.0.1. Do not edit.\n")
file(WRITE "${work}/MixShader.cpp" "// Generated by shader_program_tool 0.0.1. Do not edit.\n")
run(0 Mix.vert Mix.frag --depfile deps/Mix.d)
require(MixShader.h "// Generated by ${version}. Do not edit.")
require(MixShader.cpp "// Generated by ${version}. Do not edit.")
require(deps/Mix.d "./MixShader.h ./MixShader.cpp: Mix.vert Mix.frag")
foreach (token "#version 150" "#version 300 es" "function_constant(1024)" "[[sample_mask]]"
        "tgfxBlock_Shared" "0x7230203u" "register(t1)" "@binding(3) @group(2)" "ShaderVisibility::VertexFragment"
        "vs.uniformSlots.emplace(\"Shared\"" "fs.uniformSlots.emplace(\"Shared\"")
    require(MixShader.cpp "${token}")
endforeach ()
foreach (ext h cpp)
    file(SHA256 "${work}/MixShader.${ext}" before_${ext})
endforeach ()
run(0 Mix.frag Mix.vert)
run(0 Mix.vert Mix.frag --targets gles,webgpu --out-dir "web only")
require("web only/MixShader.cpp" "#version 300 es")
require("web only/MixShader.cpp" "gl_Position.z = 2.0 * gl_Position.z - gl_Position.w")
require("web only/MixShader.cpp" "ShaderCodeFormat::WGSL")
file(READ "${work}/web only/MixShader.cpp" web)
if (web MATCHES "ShaderCodeFormat::(SPIRV|HLSL|MSL)")
    message(FATAL_ERROR "Unrequested target emitted")
endif ()

# GLES requires matching precision on shared block members, including nested structures.
file(WRITE "${work}/Precision.vert" [=[
struct Gain { highp float value; };
layout(std140) uniform Params { Gain gain; };
void main() { gl_Position = vec4(gain.value); }
]=])
file(WRITE "${work}/Precision.frag" [=[
struct Gain { mediump float value; };
layout(std140) uniform Params { Gain gain; };
out vec4 color;
void main() { color = vec4(gain.value); }
]=])
run(1 Precision.vert Precision.frag --targets gles)
if (NOT tool_error MATCHES "Conflicting uniform layouts for Gain")
    message(FATAL_ERROR "Expected a shared uniform precision mismatch, got ${tool_error}")
endif ()
run(0 Precision.vert Precision.frag --targets vulkan)

file(WRITE "${work}/ManualShader.cpp" "// handwritten")
run(1 Mix.vert Mix.frag --name Manual)
require(ManualShader.cpp "// handwritten")
if (EXISTS "${work}/ManualShader.h")
    message(FATAL_ERROR "Partial output published")
endif ()
file(WRITE "${work}/Other.frag" "#ifndef READY\n#error Missing macro\n#endif\n${fragment}")
run(2 Mix.vert Other.frag)
run(1 Mix.vert Other.frag --name Other)
run(0 Mix.vert Other.frag --name Other -D READY=1)
foreach (change "vec4 colors[2]:vec4 colors[3]" "in vec2 uv:flat in vec2 uv" "float opacity:float opacity, more"
        "void main:void broken")
    string(REPLACE ":" ";" parts "${change}")
    list(GET parts 0 old)
    list(GET parts 1 new)
    string(REPLACE "${old}" "${new}" invalid "${fragment}")
    file(WRITE "${work}/Mix.frag" "${invalid}")
    run(1 Mix.vert Mix.frag)
endforeach ()
# Rename both the declaration and its use so the fragment compiles before linking.
string(REPLACE "uv" "missing" invalid "${fragment}")
file(WRITE "${work}/Mix.frag" "${invalid}")
run(1 Mix.vert Mix.frag)
if (NOT tool_error MATCHES "Missing fragment input for uv")
    message(FATAL_ERROR "Expected a varying link failure, got ${tool_error}")
endif ()
foreach (ext h cpp)
    file(SHA256 "${work}/MixShader.${ext}" after)
    if (NOT after STREQUAL before_${ext})
        message(FATAL_ERROR "Non-deterministic or partial generation")
    endif ()
endforeach ()

# Use the second resource first. Reflection order must not become the public ABI.
file(WRITE "${work}/Order.vert" [=[
#version 300 es
void main() {
  gl_Position = vec4(float(gl_VertexID), float(gl_InstanceID), 0.0, 1.0);
}
]=])
file(WRITE "${work}/Order.frag" [=[
layout(std140) uniform First { vec4 first; };
layout(std140) uniform Second { vec4 second; };
uniform sampler2D sourceImage;
uniform sampler2D lut;
out vec4 color;
void main() {
  color = second + first + texture(lut, vec2(0.1)) + texture(sourceImage, vec2(0.2));
}
]=])
run(0 Order.vert Order.frag)
require(OrderShader.h "unsigned First = 0")
require(OrderShader.h "unsigned Second = 1")
require(OrderShader.h "unsigned sourceImage = 0")
require(OrderShader.h "unsigned lut = 1")
require(OrderShader.cpp "@binding(0) @group(2) var sourceImage")
require(OrderShader.cpp "@binding(2) @group(2) var lut")
require(OrderShader.cpp "gl_VertexID")
require(OrderShader.cpp "gl_InstanceID")
require(OrderShader.cpp "cbuffer SPIRV_Cross_VertexInfo")
require(OrderShader.cpp "+ SPIRV_Cross_BaseInstance")
require(OrderShader.cpp "+ SPIRV_Cross_BaseVertex")

# K follows the combined list, even when vertex and fragment samplers are disjoint.
file(WRITE "${work}/Slots.frag" [=[
uniform sampler2D lastImage;
out vec4 color;
void main() { color = texture(lastImage, vec2(0.5)); }
]=])
set(decls "")
set(samples "")
foreach(i RANGE 1 16)
    string(APPEND decls "uniform sampler2D v${i};\n")
    string(APPEND samples " + textureLod(v${i}, vec2(0.5), 0.0)")
    if (i GREATER_EQUAL 15)
        file(WRITE "${work}/Slots.vert" "${decls}void main() { gl_Position = vec4(0.0)${samples}; }")
        if (i EQUAL 15)
            run(0 Slots.vert Slots.frag --targets d3d12 --check)
        else ()
            run(1 Slots.vert Slots.frag --targets d3d12 --check)
            if (NOT tool_error MATCHES "D3D12 sampler slot limit exceeded by lastImage")
                message(FATAL_ERROR "Missing physical slot diagnostic: ${tool_error}")
            endif ()
            run(0 Slots.vert Slots.frag --targets glsl --check)
            file(WRITE "${work}/Many.frag" "${decls}uniform sampler2D lastImage; out vec4 color;
                void main() { color = texture(lastImage, vec2(0.5))${samples}; }")
            run(1 Instance.vert Many.frag --name Many --targets metal --check)
            if (NOT tool_error MATCHES "Metal sampler slot limit exceeded")
                message(FATAL_ERROR "Missing Metal slot diagnostic: ${tool_error}")
            endif ()
        endif ()
    endif ()
endforeach()

# Shader model 5.0 has 14 constant buffers per stage, including any auxiliary buffer.
set(blocks "")
set(values "")
foreach(i RANGE 1 15)
    string(APPEND blocks "layout(std140) uniform Block${i} { vec4 value${i}; };\n")
    string(APPEND values " + value${i}")
    if (i EQUAL 14)
        file(WRITE "${work}/Buffers.vert" "${blocks}void main() { gl_Position = vec4(0.0)${values}; }")
        run(0 Buffers.vert Clip.frag --name Buffers --targets d3d12 --check)
        file(WRITE "${work}/Buffers.vert" "${blocks}void main() { gl_Position = vec4(gl_VertexID)${values}; }")
        run(1 Buffers.vert Clip.frag --name Buffers --targets d3d12 --check)
        if (NOT tool_error MATCHES "slot limit exceeded by SPIRV_Cross_VertexInfo")
            message(FATAL_ERROR "Missing auxiliary constant buffer diagnostic: ${tool_error}")
        endif ()
    elseif (i EQUAL 15)
        file(WRITE "${work}/Buffers.vert" "${blocks}void main() { gl_Position = vec4(0.0)${values}; }")
        run(1 Buffers.vert Clip.frag --name Buffers --targets d3d12 --check)
        if (NOT tool_error MATCHES "D3D12 constant buffer slot limit")
            message(FATAL_ERROR "Missing constant buffer diagnostic: ${tool_error}")
        endif ()
    endif ()
endforeach ()

# Draw indices cause SPIRV-Cross to inject a cbuffer with two globals.
file(WRITE "${work}/Index.vert" [=[
layout(std140) uniform Offset { vec4 shift; };
in vec2 position;
void main() { gl_Position = shift + vec4(position, float(gl_VertexID), 1.0); }
]=])
run(1 Index.vert Order.frag --name Index --check --targets d3d12 -D Offset=SPIRV_Cross_VertexInfo)
foreach (name BaseVertex BaseInstance)
    run(1 Index.vert Order.frag --name Index --check --targets d3d12 -D position=SPIRV_Cross_${name})
    if (NOT tool_error MATCHES "D3D12 reserves SPIRV_Cross_${name}")
        message(FATAL_ERROR "Missing index collision diagnostic: ${tool_error}")
    endif ()
endforeach ()
run(0 Index.vert Order.frag --name Index --check --targets vulkan -D Offset=SPIRV_Cross_VertexInfo)

# SPIRV-Cross reserves names of the form _123. GL cannot bind a silently renamed sampler.
file(WRITE "${work}/Reserved.frag" [=[
uniform sampler2D _123;
out vec4 color;
void main() { color = texture(_123, vec2(0.0)); }
]=])
run(1 Order.vert Reserved.frag --name Reserved --targets glsl)
file(WRITE "${work}/Reserved.vert" [=[
in vec2 _123;
void main() { gl_Position = vec4(_123, 0.0, 1.0); }
]=])
run(1 Reserved.vert Order.frag --name ReservedInput --targets glsl)

# shaderc may assign the same slot to implicit and explicit inputs or outputs.
file(WRITE "${work}/Locations.vert" [=[
layout(location=0) in vec2 position;
in vec2 uv;
out vec2 tc;
void main() { tc = uv; gl_Position = vec4(position, 0., 1.); }
]=])
file(WRITE "${work}/Locations.frag" [=[
in vec2 tc;
out vec4 color;
void main() { color = vec4(tc, 0., 1.); }
]=])
run(1 Locations.vert Locations.frag --targets gles,metal,vulkan,d3d12 --check)
if (NOT tool_error MATCHES "vertex SPIR-V validation failed")
    message(FATAL_ERROR "Missing vertex location diagnostic: ${tool_error}")
endif ()
file(READ "${work}/Locations.vert" locations)
string(REPLACE "in vec2 uv" "layout(location=1) in vec2 uv" fixed "${locations}")
file(WRITE "${work}/Locations.vert" "${fixed}")
run(0 Locations.vert Locations.frag --targets gles,metal,vulkan,d3d12 --check)
string(REPLACE "location=1" "location=1, component=2" shifted "${fixed}")
string(REPLACE "location=1" "location=0" packed "${shifted}")
foreach(shape shifted packed)
    file(WRITE "${work}/Component.vert" "${${shape}}")
    foreach(target glsl d3d12)
        run(1 Component.vert Locations.frag --name Component --targets ${target} --check)
        if (NOT tool_error MATCHES "Unsupported component layout")
            message(FATAL_ERROR "Missing vertex component diagnostic: ${tool_error}")
        endif ()
    endforeach()
endforeach()
run(0 Component.vert Locations.frag --name Component --targets vulkan --check)
string(REPLACE "location=0" "location=2" sparse "${fixed}")
string(REPLACE "location=1" "location=5" sparse "${sparse}")
file(WRITE "${work}/Sparse.vert" "${sparse}")
run(0 Sparse.vert Locations.frag --name Sparse --targets glsl,gles)
require(SparseShader.cpp [=[vs.glAttributeNames.emplace(2u, "position")]=])
require(SparseShader.cpp [=[vs.glAttributeNames.emplace(5u, "uv")]=])
run(0 Sparse.vert Locations.frag --name SparseWGSL --targets webgpu)
require(SparseWGSLShader.cpp "caps->maxVertexAttributes < 6u")
require(SparseWGSLShader.cpp "caps->maxInterStageLocations < 1u")
file(WRITE "${work}/Locations.vert" [=[
layout(location=0) out vec2 a;
out vec2 b;
void main() { a = vec2(0.5); b = vec2(0.1); gl_Position = vec4(1.0); }
]=])
file(WRITE "${work}/Locations.frag" [=[
in vec2 a;
in vec2 b;
out vec4 col;
void main() { col = vec4(a, b); }
]=])
run(1 Locations.vert Locations.frag --targets vulkan,d3d12 --check)

file(WRITE "${work}/Sampler.vert" [=[
uniform highp sampler2D source;
out highp vec2 uv;
void main() { uv = vec2(0.5); gl_Position = texture(source, uv); }
]=])
file(WRITE "${work}/Sampler.frag" [=[
uniform PRECISION sampler2D source;
in highp vec2 uv;
out vec4 col;
void main() { col = texture(source, uv); }
]=])
run(1 Sampler.vert Sampler.frag --check --targets gles -D PRECISION=mediump)
if (NOT tool_error MATCHES "Conflicting GLES sampler precision for source")
    message(FATAL_ERROR "Missing sampler precision diagnostic: ${tool_error}")
endif ()
run(0 Sampler.vert Sampler.frag --check --targets gles -D PRECISION=highp)
run(0 Sampler.vert Sampler.frag --check --targets glsl -D PRECISION=mediump)

foreach (type vec2 vec4)
    file(WRITE "${work}/Scalar.frag"
            "#extension GL_EXT_scalar_block_layout : require\n"
            "layout(LAYOUT) uniform Params { float a; ${type} b; };\n"
            "out vec4 color; void main() { color = vec4(a + b.x); }")
    run(1 Order.vert Scalar.frag --name Scalar --targets vulkan --check -D LAYOUT=scalar)
    if (NOT tool_error MATCHES "Params.b: invalid std140 layout")
        message(FATAL_ERROR "Missing field alignment diagnostic: ${tool_error}")
    endif ()
    run(0 Order.vert Scalar.frag --name Scalar --targets vulkan --check -D LAYOUT=std140)
endforeach ()

file(WRITE "${work}/Component.vert" [=[
layout(location=0) out float u;
void main() { u = 1.0; gl_Position = vec4(0.0); }
]=])
file(WRITE "${work}/Component.frag" [=[
layout(location=0, component=1) in float u;
out vec4 color;
void main() { color = vec4(u); }
]=])
run(1 Component.vert Component.frag --targets vulkan)

file(WRITE "${work}/Output.frag" [=[
layout(location=1) out vec4 color;
void main() { color = vec4(1.0); }
]=])
run(1 Order.vert Output.frag --name Output --targets gles)
run(0 Order.vert Output.frag --name Output --targets vulkan)
file(WRITE "${work}/Output.frag" "void main() { gl_FragDepth = 0.5; }")
run(0 Order.vert Output.frag --name Output --targets glsl,gles)

file(WRITE "${work}/Hidden.frag" [=[
struct Thing { float a; };
layout(std140) uniform Params { Thing pair; float Thing; Thing later; } p;
out vec4 color;
void main() { color = vec4(p.pair.a + p.Thing + p.later.a); }
]=])
run(0 Order.vert Hidden.frag --name Hidden --targets vulkan)
require(HiddenShader.h "struct Thing later;")
