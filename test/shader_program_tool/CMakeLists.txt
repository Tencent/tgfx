# Compile generated programs against public SDK headers only.
include("${TGFX_SOURCE_DIR}/cmake/TgfxShader.cmake")
add_library(shader_program_tool_generated_test OBJECT EXCLUDE_FROM_ALL GeneratedProgramTest.cpp)
foreach (name Mix Blur)
    tgfx_add_shader(shader_program_tool_generated_test NAME ${name}
            VERTEX Common.vert FRAGMENT "${name}.frag")
endforeach ()
tgfx_add_shader(shader_program_tool_generated_test NAME Field
        VERTEX Common.vert FRAGMENT Mix.frag TARGETS vulkan DEFINES exposure=offsetof)
target_include_directories(shader_program_tool_generated_test PRIVATE "${TGFX_SOURCE_DIR}/include")
add_test(NAME shader_program_tool-compile COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}"
        --target shader_program_tool_generated_test --config "$<CONFIG>")
add_test(NAME shader_program_tool-cli COMMAND "${CMAKE_COMMAND}" "-DTOOL=$<TARGET_FILE:shader_program_tool>"
        "-DSDK_VERSION=${TGFX_VERSION}" -P "${CMAKE_CURRENT_SOURCE_DIR}/ProgramTest.cmake")
