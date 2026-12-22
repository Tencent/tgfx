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

function(compile_effect effect vertex fragment)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${effect}Shader")
    add_custom_command(OUTPUT "${output}.h" "${output}.cpp"
            COMMAND "${tool}" "${vertex}" "${fragment}" --name "${effect}" --targets "${backends}"
                    --out-dir "${CMAKE_CURRENT_BINARY_DIR}" ${ARGN}
            DEPENDS ${dependency} "${tool}" "${vertex}" "${fragment}"
            VERBATIM)
    target_sources(tgfx_test_effects PRIVATE "${output}.cpp" "${output}.h")
endfunction()

add_library(tgfx_test_effects STATIC)
foreach (effect IN LISTS effects)
    compile_effect(${effect} "${CMAKE_CURRENT_SOURCE_DIR}/${effect}.vert"
                   "${CMAKE_CURRENT_SOURCE_DIR}/${effect}.frag")
endforeach ()

# Exercise the same shared vertex stage and std140 layouts as the standalone CLI tests.
set(fixtures "${TGFX_SOURCE_DIR}/test/shader_program_tool")
compile_effect(Blur "${fixtures}/Common.vert" "${fixtures}/Blur.frag")
set(native_options)
if (TGFX_USE_D3D12 AND CMAKE_HOST_WIN32)
    set(native_options --dxbc)
elseif (TGFX_USE_METAL AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    option(TGFX_TEST_METALLIB "Test precompiled Metal programs (requires Xcode Metal tools)" OFF)
    if (TGFX_TEST_METALLIB)
        set(native_options --metallib macosx --min-os 12.0)
    endif ()
endif ()
compile_effect(Mix "${fixtures}/Common.vert" "${fixtures}/Mix.frag" ${native_options})

target_include_directories(tgfx_test_effects PUBLIC "${CMAKE_CURRENT_BINARY_DIR}"
        PRIVATE "${TGFX_SOURCE_DIR}/include")

# Run the SDK example through the same GPU tests as the in-tree effects.
set(example "${TGFX_SOURCE_DIR}/tools/shader_program_tool/example")
compile_effect(Gain "${example}/Gain.vert" "${example}/Gain.frag")
target_sources(tgfx_test_effects PRIVATE "${example}/GainEffect.cpp")
target_include_directories(tgfx_test_effects PUBLIC "${example}")
