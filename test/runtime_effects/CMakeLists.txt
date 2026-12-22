# Compile test effects with the host tool. Both native test runners consume the same outputs.
if (TGFX_SHADER_TOOL_FROM_HOST)
    set(tool "${TGFX_PROGRAM_TOOL_COMMAND}")
    set(dependency tgfx_host_shader_tool)
else ()
    set(tool "$<TARGET_FILE:shader_program_tool>")
    set(dependency shader_program_tool)
endif ()

set(effects ArrayVarying CornerPin MultisampleTest)
if (TGFX_USE_WEBGPU)
    set(backends webgpu)
    list(APPEND effects OptionalSampler)
elseif (EMSCRIPTEN)
    set(backends gles)
elseif (TGFX_USE_METAL)
    set(backends metal)
elseif (TGFX_USE_VULKAN)
    set(backends vulkan)
elseif (TGFX_USE_D3D12)
    set(backends d3d12)
else ()
    set(backends glsl,gles)
endif ()

set(sources)
foreach (effect IN LISTS effects)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${effect}Shader")
    set(vertex "${CMAKE_CURRENT_SOURCE_DIR}/${effect}.vert")
    set(fragment "${CMAKE_CURRENT_SOURCE_DIR}/${effect}.frag")
    add_custom_command(OUTPUT "${output}.h" "${output}.cpp"
            COMMAND "${tool}" "${vertex}" "${fragment}" --targets "${backends}"
                    --out-dir "${CMAKE_CURRENT_BINARY_DIR}"
            DEPENDS ${dependency} "${tool}" "${vertex}" "${fragment}"
            VERBATIM)
    list(APPEND sources "${output}.cpp" "${output}.h")
endforeach ()

add_library(tgfx_test_effects STATIC ${sources})
target_include_directories(tgfx_test_effects PUBLIC "${CMAKE_CURRENT_BINARY_DIR}"
        PRIVATE "${TGFX_SOURCE_DIR}/include")
