# The public tool can also be configured without building the internal library tool.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.10)
    # vendor.cmake reads the C compiler and its MSVC architecture even for a C++ tool.
    project(shader_program_tool LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    get_filename_component(TGFX_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    option(TGFX_OFFLINE "Use locally synced shaderc dependencies" OFF)
    set(TGFX_BUILD_SHADER_PROGRAM_TOOL ON)
    set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR ON)
    include("${TGFX_SOURCE_DIR}/cmake/TgfxCompileOptions.cmake")
    tgfx_append_warning_options()
    include("${TGFX_SOURCE_DIR}/cmake/TgfxShaderCompiler.cmake")
endif ()

tgfx_spirv_cross_adapter(ProgramCompiler.cpp)
add_executable(shader_program_tool main.cpp ProgramCompiler.cpp ProgramCodegen.cpp NativeCompiler.cpp)
if (NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set_target_properties(shader_program_tool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif ()
target_compile_definitions(shader_program_tool PRIVATE TGFX_SHADER_VERSION="${TGFX_VERSION}")
target_link_libraries(shader_program_tool PRIVATE tgfx_shader_compiler)
target_include_directories(shader_program_tool PRIVATE "${TGFX_SOURCE_DIR}/src")
target_include_directories(shader_program_tool SYSTEM PRIVATE
        "${TGFX_SOURCE_DIR}/third_party/SPIRV-Cross"
        "${TGFX_SOURCE_DIR}/third_party/shaderc/libshaderc/include"
        "${TGFX_SOURCE_DIR}/third_party/shaderc/libshaderc_util/include"
        "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/glslang"
        "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-tools/include")
if (WIN32)
    target_link_libraries(shader_program_tool PRIVATE d3dcompiler)
endif ()
target_compile_options(shader_program_tool PRIVATE ${TGFX_COMPILE_OPTIONS})
add_custom_command(TARGET shader_program_tool POST_BUILD
        COMMAND ${CMAKE_COMMAND} "-DTOOL=$<TARGET_FILE:shader_program_tool>"
        "-DEXPECTED=shader_program_tool ${TGFX_VERSION}"
        -P "${TGFX_SOURCE_DIR}/cmake/VerifyHostTool.cmake"
        VERBATIM)
if (TGFX_BUILD_SHADER_PROGRAM_TOOL)
    install(TARGETS shader_program_tool RUNTIME DESTINATION bin COMPONENT shader_program_tool)
    configure_file("${TGFX_SOURCE_DIR}/cmake/TgfxShader.cmake" TgfxShader.cmake @ONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/TgfxShader.cmake"
            DESTINATION share/shader_program_tool/cmake COMPONENT shader_program_tool)
    install(FILES README.md "${TGFX_SOURCE_DIR}/LICENSE.txt"
            DESTINATION share/shader_program_tool COMPONENT shader_program_tool)
    install(FILES example/CMakeLists.txt example/Gain.vert example/Gain.frag example/GainEffect.h example/GainEffect.cpp
            DESTINATION share/shader_program_tool/example COMPONENT shader_program_tool)
    foreach (dep shaderc SPIRV-Cross tint tint/third_party/abseil-cpp shaderc/third_party/glslang
            shaderc/third_party/spirv-tools shaderc/third_party/spirv-headers)
        get_filename_component(name "${dep}" NAME)
        file(GLOB notices "${TGFX_SOURCE_DIR}/third_party/${dep}/LICENSE"
                "${TGFX_SOURCE_DIR}/third_party/${dep}/LICENSE.txt"
                "${TGFX_SOURCE_DIR}/third_party/${dep}/NOTICE")
        install(FILES ${notices} DESTINATION "share/shader_program_tool/licenses/${name}"
                COMPONENT shader_program_tool)
    endforeach ()
endif ()

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
    if (BUILD_TESTING)
        add_subdirectory("${TGFX_SOURCE_DIR}/test/shader_program_tool" shader_program_tool_tests)
    endif ()
endif ()
