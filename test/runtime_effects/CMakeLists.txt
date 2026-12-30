include("${TGFX_SOURCE_DIR}/cmake/TgfxShader.cmake")

set(effects ArrayVarying CornerPin Facing MultisampleTest)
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

add_library(tgfx_test_effects STATIC)
foreach (effect IN LISTS effects)
    tgfx_add_shader(tgfx_test_effects VERTEX "${effect}.vert" FRAGMENT "${effect}.frag"
            TARGETS ${backends})
endforeach ()

# Exercise the same shared vertex stage and std140 layouts as the standalone CLI tests.
set(fixtures "${TGFX_SOURCE_DIR}/test/shader_program_tool")
tgfx_add_shader(tgfx_test_effects NAME Blur VERTEX "${fixtures}/Common.vert"
        FRAGMENT "${fixtures}/Blur.frag" TARGETS ${backends})
set(native_options)
if (TGFX_USE_D3D12 AND CMAKE_HOST_WIN32)
    set(native_options OPTIONS --dxbc)
elseif (TGFX_USE_METAL AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    option(TGFX_TEST_METALLIB "Test precompiled Metal programs (requires Xcode Metal tools)" OFF)
    if (TGFX_TEST_METALLIB)
        set(native_options OPTIONS --metallib macosx --min-os 12.0)
    endif ()
endif ()
tgfx_add_shader(tgfx_test_effects NAME Mix VERTEX "${fixtures}/Common.vert"
        FRAGMENT "${fixtures}/Mix.frag" TARGETS ${backends} ${native_options})

# Run the SDK example through the same GPU tests as the in-tree effects.
set(example "${TGFX_SOURCE_DIR}/tools/shader_program_tool/example")
tgfx_add_shader(tgfx_test_effects NAME Gain VERTEX "${example}/Gain.vert"
        FRAGMENT "${example}/Gain.frag" TARGETS ${backends})
target_sources(tgfx_test_effects PRIVATE "${example}/GainEffect.cpp")
# The test runners also include generated headers directly.
get_target_property(generated_dirs tgfx_test_effects INCLUDE_DIRECTORIES)
target_include_directories(tgfx_test_effects PUBLIC "${example}" INTERFACE ${generated_dirs}
        PRIVATE "${TGFX_SOURCE_DIR}/include")
