# Compile both generated programs against public SDK headers only. Neither target needs a GPU.
set(shader_sources)
foreach (name Mix Blur)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${name}Shader")
    add_custom_command(OUTPUT "${output}.cpp" "${output}.h"
            COMMAND $<TARGET_FILE:shader_program_tool> Common.vert "${name}.frag"
                    --name ${name} --out-dir "${CMAKE_CURRENT_BINARY_DIR}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            DEPENDS shader_program_tool Common.vert "${name}.frag"
            VERBATIM)
    list(APPEND shader_sources "${output}.cpp" "${output}.h")
endforeach ()
add_library(shader_program_tool_generated_test OBJECT EXCLUDE_FROM_ALL GeneratedProgramTest.cpp ${shader_sources})
target_include_directories(shader_program_tool_generated_test PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}" "${TGFX_SOURCE_DIR}/include")
add_test(NAME shader_program_tool-compile COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}"
        --target shader_program_tool_generated_test --config "$<CONFIG>")
add_test(NAME shader_program_tool-cli COMMAND "${CMAKE_COMMAND}" "-DTOOL=$<TARGET_FILE:shader_program_tool>"
        "-DSDK_VERSION=${TGFX_VERSION}" -P "${CMAKE_CURRENT_SOURCE_DIR}/ProgramTest.cmake")
