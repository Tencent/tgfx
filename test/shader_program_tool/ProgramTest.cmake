cmake_minimum_required(VERSION 3.10)
set(work "${CMAKE_CURRENT_BINARY_DIR}/cli")
file(MAKE_DIRECTORY "${work}")
function(run expected)
    execute_process(COMMAND "${TOOL}" ${ARGN} WORKING_DIRECTORY "${work}"
            RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if (NOT "${status}" STREQUAL "${expected}")
        message(FATAL_ERROR "shader_program_tool ${ARGN} returned ${status}\n${out}${err}")
    endif ()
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
run(0 --version)
run(0 --help)
run(2 Mix.vert)
run(2 Mix.vert Mix.frag --name ../Escape)
run(2 Mix.vert Mix.frag --targets invalid)
run(2 Mix.vert Mix.frag --metallib macosx)
run(0 Mix.vert Mix.frag --depfile deps/Mix.d)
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
require("web only/MixShader.cpp" "ShaderCodeFormat::WGSL")
file(READ "${work}/web only/MixShader.cpp" web)
if (web MATCHES "ShaderCodeFormat::(SPIRV|HLSL|MSL)")
    message(FATAL_ERROR "Unrequested target emitted")
endif ()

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
        "in vec2 uv:in vec2 missing" "void main:void broken")
    string(REPLACE ":" ";" parts "${change}")
    list(GET parts 0 old)
    list(GET parts 1 new)
    string(REPLACE "${old}" "${new}" invalid "${fragment}")
    file(WRITE "${work}/Mix.frag" "${invalid}")
    run(1 Mix.vert Mix.frag)
endforeach ()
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

# SPIRV-Cross reserves names of the form _123. GL cannot bind a silently renamed sampler.
file(WRITE "${work}/Reserved.frag" [=[
uniform sampler2D _123;
out vec4 color;
void main() { color = texture(_123, vec2(0.0)); }
]=])
run(1 Order.vert Reserved.frag --name Reserved --targets glsl)
