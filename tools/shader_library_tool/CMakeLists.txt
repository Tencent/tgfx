# The build-time shader tool: it scans src/gpu/shaders/glsl, translates every operator source into
# the requested language sections and writes the single shader library bundle. It runs on the build
# host only and links no GPU backend, so this project needs neither a backend nor any GPU library.
#
# This file is the single definition of the tool's targets. It is configured two ways:
#   * standalone (cmake -S tools/shader_library_tool -B <dir>): the host sub-build of a cross build
#     (Android, iOS, OHOS, Web), which must not compile the tool with the target toolchain.
#   * add_subdirectory from the tgfx root: a native build, where ShaderLibraryToolTest links the
#     library the same way the executable does.
# The root passes TGFX_SOURCE_DIR, TGFX_SHADER_LIBRARY_LANGUAGES, TGFX_SHADER_BUNDLE_COMPRESSION and
# TGFX_SHADER_TOOL_NEEDS_TRANSLATOR in; a standalone configure derives what it needs itself.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.10)
    # vendor.cmake reads the C compiler and its MSVC architecture even for a C++ tool.
    project(shader_library_tool LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    get_filename_component(TGFX_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    option(TGFX_OFFLINE
            "Skip the configure-time shaderc dependency sync -- an offline build runs the sync itself first" OFF)
    if (NOT DEFINED TGFX_SHADER_LIBRARY_LANGUAGES)
        set(TGFX_SHADER_LIBRARY_LANGUAGES "glsl")
    endif ()
    if (NOT DEFINED TGFX_SHADER_BUNDLE_COMPRESSION)
        set(TGFX_SHADER_BUNDLE_COMPRESSION "none")
    endif ()
    # shaderc and SPIRV-Cross are the translation layer: a bundle that packs the GLSL section alone
    # is raw text and needs neither.
    set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR OFF)
    if (TGFX_SHADER_TOOL_STRICT OR NOT TGFX_SHADER_LIBRARY_LANGUAGES STREQUAL "glsl")
        set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR ON)
    endif ()
    include("${TGFX_SOURCE_DIR}/cmake/TgfxCompileOptions.cmake")
    tgfx_append_warning_options()
endif ()

option(TGFX_BUILD_SHADER_PROGRAM_TOOL "Build the standalone shader_program_tool application shader compiler" OFF)
if (TGFX_BUILD_SHADER_PROGRAM_TOOL OR TGFX_BUILD_TEST_PROGRAMS)
    set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR ON)
endif ()

include("${TGFX_SOURCE_DIR}/cmake/TgfxShaderCompiler.cmake")

file(GLOB_RECURSE SHADER_TOOL_FILES CONFIGURE_DEPENDS "cli/*.cpp" "compile/*.cpp" "core/*.cpp")
list(REMOVE_ITEM SHADER_TOOL_FILES ${SHARED_COMPILER_FILES})
add_library(shader_library_tool_core STATIC ${SHADER_TOOL_FILES})
target_link_libraries(shader_library_tool_core PUBLIC tgfx_shader_compiler)
target_include_directories(shader_library_tool_core PUBLIC "${TGFX_SOURCE_DIR}/src")
target_compile_options(shader_library_tool_core PRIVATE ${TGFX_COMPILE_OPTIONS})

if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    # The SPIR-V section optimizes its exported modules. The optimizer travels inside the shaderc
    # archive the tool already links, so only its headers are needed here.
    target_include_directories(shader_library_tool_core SYSTEM PRIVATE
            "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-tools/include")
endif ()
if (TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "zlib")
    add_vendor_target(shader-bundle-vendor STATIC_VENDORS zlib CONFIG_DIR "${TGFX_SOURCE_DIR}")
    add_dependencies(shader_library_tool_core shader-bundle-vendor)
    find_vendor_libraries(shader-bundle-vendor STATIC SHADER_BUNDLE_VENDOR_LIBS)
    target_link_libraries(shader_library_tool_core PRIVATE ${SHADER_BUNDLE_VENDOR_LIBS})
    target_include_directories(shader_library_tool_core SYSTEM PRIVATE
            "${TGFX_SOURCE_DIR}/third_party/out/zlib/${INCLUDE_ENTRY}")
    target_compile_definitions(shader_library_tool_core PRIVATE TGFX_SHADER_TOOL_HAS_ZLIB=1)
elseif (NOT TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "none")
    message(FATAL_ERROR
            "TGFX_SHADER_BUNDLE_COMPRESSION must be 'none' or 'zlib', got "
            "'${TGFX_SHADER_BUNDLE_COMPRESSION}'.")
endif ()

add_executable(shader_library_tool "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
install(TARGETS shader_library_tool RUNTIME DESTINATION bin COMPONENT shader_library_tool)
target_link_libraries(shader_library_tool PRIVATE shader_library_tool_core)
target_compile_definitions(shader_library_tool PRIVATE TGFX_SHADER_VERSION="${TGFX_VERSION}")
target_compile_options(shader_library_tool PRIVATE ${TGFX_COMPILE_OPTIONS})

# A cross build's host sub-build can inherit the target's SDK or toolchain, and the tool would then
# link as a target binary: the bundle rule kills it or fails to execute it, which reads as an
# unrelated failure. Verify the host binary format right after the link on every platform.
add_custom_command(TARGET shader_library_tool POST_BUILD
        COMMAND ${CMAKE_COMMAND} "-DTOOL=$<TARGET_FILE:shader_library_tool>"
        "-DEXPECTED=shader_library_tool ${TGFX_VERSION}"
        -P "${TGFX_SOURCE_DIR}/cmake/VerifyHostTool.cmake"
        VERBATIM)

if (TGFX_BUILD_SHADER_PROGRAM_TOOL OR TGFX_BUILD_TEST_PROGRAMS)
    add_subdirectory(../shader_program_tool "${CMAKE_CURRENT_BINARY_DIR}/program")
endif ()

# The standalone host build owns the clean bundle matrix. CTest drives the same C++ tool that
# generates a product build's bundle: every shape is generated twice from an empty directory, all
# five outputs are compared, and the independent C++ verifier accepts the first copy. No shell or
# scripting runtime sits between the test and the tool.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
    if (BUILD_TESTING)
        if (TGFX_BUILD_SHADER_PROGRAM_TOOL)
            add_subdirectory("${TGFX_SOURCE_DIR}/test/shader_program_tool" shader_program_tool_tests)
        endif ()
        add_test(NAME shader-library-locate COMMAND shader_library_tool
                --shader-dir "${TGFX_SOURCE_DIR}/src/gpu/shaders/glsl" --locate ops::AlphaThreshold)
        set_tests_properties(shader-library-locate PROPERTIES
                PASS_REGULAR_EXPRESSION "alpha[.]glsl:[1-9][0-9]*")
        if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
            add_test(NAME shader-library-check-file COMMAND shader_library_tool
                    --shader-dir "${TGFX_SOURCE_DIR}/src/gpu/shaders/glsl"
                    --check-file fn/color/alpha.glsl)
            add_test(NAME shader-library-check COMMAND shader_library_tool
                    --shader-dir "${TGFX_SOURCE_DIR}/src/gpu/shaders/glsl" --check)
        endif ()
        set(SHADER_BUNDLE_MATRIX_LANGUAGES)
        set(SHADER_BUNDLE_MATRIX_HAS_ALL_LANGUAGES ON)
        foreach (LANGUAGE glsl msl hlsl wgsl spirv)
            if (TGFX_SHADER_LIBRARY_LANGUAGES MATCHES "(^|,)${LANGUAGE}(,|$)")
                list(APPEND SHADER_BUNDLE_MATRIX_LANGUAGES "${LANGUAGE}")
            else ()
                set(SHADER_BUNDLE_MATRIX_HAS_ALL_LANGUAGES OFF)
            endif ()
        endforeach ()
        if (SHADER_BUNDLE_MATRIX_HAS_ALL_LANGUAGES)
            list(APPEND SHADER_BUNDLE_MATRIX_LANGUAGES
                    "glsl,msl" "glsl,hlsl" "glsl,wgsl" "glsl,spirv"
                    "glsl,msl,hlsl,wgsl,spirv")
        endif ()
        set(SHADER_BUNDLE_MATRIX_COMPRESSIONS none)
        if (TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "zlib")
            list(APPEND SHADER_BUNDLE_MATRIX_COMPRESSIONS zlib)
        endif ()

        set(SHADER_BUNDLE_MATRIX_DIR "${CMAKE_CURRENT_BINARY_DIR}/bundle-matrix")
        set(SHADER_BUNDLE_MATRIX_OUTPUTS
                shader_library.bundle
                GeneratedOperatorIDs.h
                GeneratedOperatorManifest.h
                GeneratedOperatorManifest.cpp
                GeneratedOps.gen.h)
        foreach (COMPRESSION ${SHADER_BUNDLE_MATRIX_COMPRESSIONS})
            foreach (LANGUAGES ${SHADER_BUNDLE_MATRIX_LANGUAGES})
                string(REPLACE "," "-" SPEC_ID "${LANGUAGES}")
                set(TEST_PREFIX "shader-bundle-${COMPRESSION}-${SPEC_ID}")
                set(SPEC_DIR "${SHADER_BUNDLE_MATRIX_DIR}/${COMPRESSION}/${SPEC_ID}")
                set(FIRST_DIR "${SPEC_DIR}/first")
                set(SECOND_DIR "${SPEC_DIR}/second")

                add_test(NAME ${TEST_PREFIX}-clean
                        COMMAND ${CMAKE_COMMAND} -E rm -rf "${SPEC_DIR}")
                set_tests_properties(${TEST_PREFIX}-clean PROPERTIES
                        FIXTURES_SETUP "${TEST_PREFIX}-clean")

                foreach (RUN first second)
                    if ("${RUN}" STREQUAL "first")
                        set(RUN_DIR "${FIRST_DIR}")
                    else ()
                        set(RUN_DIR "${SECOND_DIR}")
                    endif ()
                    add_test(NAME ${TEST_PREFIX}-generate-${RUN}
                            COMMAND $<TARGET_FILE:shader_library_tool>
                            --shader-dir "${TGFX_SOURCE_DIR}/src/gpu/shaders/glsl"
                            --library-bundle "${RUN_DIR}/shader_library.bundle"
                            --library-languages "${LANGUAGES}"
                            --library-compression "${COMPRESSION}")
                    set_tests_properties(${TEST_PREFIX}-generate-${RUN} PROPERTIES
                            FIXTURES_REQUIRED "${TEST_PREFIX}-clean"
                            FIXTURES_SETUP "${TEST_PREFIX}-${RUN}")
                endforeach ()

                foreach (OUTPUT ${SHADER_BUNDLE_MATRIX_OUTPUTS})
                    string(REPLACE "." "-" OUTPUT_ID "${OUTPUT}")
                    add_test(NAME ${TEST_PREFIX}-compare-${OUTPUT_ID}
                            COMMAND ${CMAKE_COMMAND} -E compare_files
                            "${FIRST_DIR}/${OUTPUT}" "${SECOND_DIR}/${OUTPUT}")
                    set_tests_properties(${TEST_PREFIX}-compare-${OUTPUT_ID} PROPERTIES
                            FIXTURES_REQUIRED "${TEST_PREFIX}-first;${TEST_PREFIX}-second")
                endforeach ()

                add_test(NAME ${TEST_PREFIX}-verify
                        COMMAND $<TARGET_FILE:shader_library_tool>
                        --verify-bundle "${FIRST_DIR}/shader_library.bundle"
                        --expect-languages "${LANGUAGES}")
                set_tests_properties(${TEST_PREFIX}-verify PROPERTIES
                        FIXTURES_REQUIRED "${TEST_PREFIX}-first")
            endforeach ()
        endforeach ()
    endif ()
endif ()
