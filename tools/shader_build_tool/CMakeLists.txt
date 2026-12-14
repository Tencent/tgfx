# The build-time shader tool: it scans src/gpu/shaders/glsl, translates every operator source into
# the requested language sections and writes the single shader library bundle. It runs on the build
# host only and links no GPU backend, so this project needs neither a backend nor any GPU library.
#
# This file is the single definition of the tool's targets. It is configured two ways:
#   * standalone (cmake -S tools/shader_build_tool -B <dir>): the host sub-build of a cross build
#     (Android, iOS, OHOS, Web), which must not compile the tool with the target toolchain.
#   * add_subdirectory from the tgfx root: a native build, where ShaderBuildToolTest links the
#     library the same way the executable does.
# The root passes TGFX_SOURCE_DIR, TGFX_SHADER_LIBRARY_LANGUAGES, TGFX_SHADER_BUNDLE_COMPRESSION and
# TGFX_SHADER_TOOL_NEEDS_TRANSLATOR in; a standalone configure derives what it needs itself.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.10)
    project(tgfx_shader_build_tool CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(TGFX_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../..")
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
    if (NOT TGFX_SHADER_LIBRARY_LANGUAGES STREQUAL "glsl")
        set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR ON)
    endif ()
    include("${TGFX_SOURCE_DIR}/cmake/TgfxCompileOptions.cmake")
    tgfx_append_warning_options()
endif ()

include("${TGFX_SOURCE_DIR}/third_party/vendor_tools/vendor.cmake")
include("${TGFX_SOURCE_DIR}/cmake/TgfxShaderc.cmake")
include("${TGFX_SOURCE_DIR}/cmake/TgfxTint.cmake")
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    tgfx_sync_shaderc_deps()
endif ()

# A host without vendored shaderc/SPIRV-Cross can still build the tool when no translated section is
# needed. Otherwise the configure stops with an explanation: every build generates its own bundle,
# there is no published-bundle fallback. The check runs automatically against the host platform
# vendor.json covers, so the stop happens at configure time instead of mid-build.
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR AND
        NOT CMAKE_HOST_SYSTEM_NAME MATCHES "Darwin|Windows|Linux")
    message(FATAL_ERROR
            "This build needs a translated shader bundle, but shader_build_tool cannot be built on "
            "the host (${CMAKE_HOST_SYSTEM_NAME}): vendor.json vendors shaderc and SPIRV-Cross for "
            "mac, win and linux hosts only, and the tool runs on the build host alone. Build from "
            "one of those hosts, or keep TGFX_SHADER_LIBRARY_LANGUAGES at \"glsl\".")
endif ()

# The include root exposed to the tool is `src` — every shared header spells its path as gpu/... or
# core/utils/..., and an include path is a directory root, so the per-header boundary (contract layer
# plus declaration layer only) is what ShaderBuildToolTest's LayeringTest enforces, not this list.
# The runtime's public API root (`include`, the tgfx/... headers) is deliberately not exposed: the
# tool has no business with it.
#
# The tool is two targets so its parts can be unit tested without running a process:
#   shader_build_tool_core  every source of the tool except main.cpp, as a static library
#   shader_build_tool       main.cpp only: the command line that drives the library
# The sources live in sublayer directories (core/, compile/, cli/), so the glob is recursive and a
# moved file needs no CMake change.
file(GLOB_RECURSE SHADER_TOOL_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*.cpp")
list(REMOVE_ITEM SHADER_TOOL_FILES "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
add_library(shader_build_tool_core STATIC ${SHADER_TOOL_FILES})
target_include_directories(shader_build_tool_core PUBLIC "${TGFX_SOURCE_DIR}/src" "${CMAKE_CURRENT_LIST_DIR}")
target_include_directories(shader_build_tool_core SYSTEM PUBLIC
        "${TGFX_SOURCE_DIR}/third_party/shaderc/libshaderc/include"
        "${TGFX_SOURCE_DIR}/third_party/SPIRV-Cross")
target_compile_options(shader_build_tool_core PRIVATE ${TGFX_COMPILE_OPTIONS})
if (WIN32)
    target_compile_definitions(shader_build_tool_core PUBLIC NOMINMAX _USE_MATH_DEFINES)
endif ()

# Keep build-time compiler dependencies isolated from the runtime tgfx archive. The translator and
# the optional bundle compressor are independent: a raw GLSL bundle needs neither, while a zlib
# container may be built without any translator.
set(SHADER_TOOL_STATIC_VENDORS)
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    list(APPEND SHADER_TOOL_STATIC_VENDORS shaderc SPIRV-Cross)
endif ()
if (TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "zlib")
    list(APPEND SHADER_TOOL_STATIC_VENDORS zlib)
elseif (NOT TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "none")
    message(FATAL_ERROR
            "TGFX_SHADER_BUNDLE_COMPRESSION must be 'none' or 'zlib', got "
            "'${TGFX_SHADER_BUNDLE_COMPRESSION}'.")
endif ()
if (SHADER_TOOL_STATIC_VENDORS)
    add_vendor_target(shader-tool-vendor STATIC_VENDORS ${SHADER_TOOL_STATIC_VENDORS}
            CONFIG_DIR "${TGFX_SOURCE_DIR}")
    add_dependencies(shader_build_tool_core shader-tool-vendor)
    find_vendor_libraries(shader-tool-vendor STATIC SHADER_TOOL_VENDOR_LIBS)
    target_link_libraries(shader_build_tool_core PUBLIC ${SHADER_TOOL_VENDOR_LIBS})
endif ()
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR)
    # Defined exactly when the translation layer is linked; the tool's ShaderCompiler turns the
    # translation entry points into loud failures otherwise.
    target_compile_definitions(shader_build_tool_core PRIVATE TGFX_SHADER_TOOL_HAS_TRANSLATOR=1)
    # The SPIR-V section optimizes its exported modules. The optimizer travels inside the shaderc
    # archive the tool already links, so only its headers are needed here.
    target_include_directories(shader_build_tool_core SYSTEM PRIVATE
            "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-tools/include")
endif ()
if (TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "zlib")
    target_include_directories(shader_build_tool_core SYSTEM PRIVATE
            "${TGFX_SOURCE_DIR}/third_party/out/zlib/${INCLUDE_ENTRY}")
    target_compile_definitions(shader_build_tool_core PRIVATE TGFX_SHADER_TOOL_HAS_ZLIB=1)
endif ()

add_executable(shader_build_tool "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
target_link_libraries(shader_build_tool PRIVATE shader_build_tool_core)
target_compile_options(shader_build_tool PRIVATE ${TGFX_COMPILE_OPTIONS})

if (APPLE)
    # A cross build's host sub-build can inherit the target's SDK, and the tool would then link as an
    # iOS binary: macOS kills it the moment the bundle rule runs it, which reads as an unrelated
    # failure. Fail here, right after the link, with a message that names the cause.
    add_custom_command(TARGET shader_build_tool POST_BUILD
            COMMAND ${CMAKE_COMMAND} "-DTOOL=$<TARGET_FILE:shader_build_tool>"
            -P "${TGFX_SOURCE_DIR}/cmake/VerifyHostTool.cmake"
            VERBATIM)
endif ()

if (TGFX_SHADER_LIBRARY_LANGUAGES MATCHES "wgsl")
    tgfx_setup_tint()
    # Tint is used by the shader tool's compile layer, never by the runtime archive.
    target_include_directories(shader_build_tool_core SYSTEM PRIVATE
            "${TGFX_SOURCE_DIR}/third_party/tint" "${TGFX_SOURCE_DIR}/third_party/tint/include")
    target_link_libraries(shader_build_tool_core PUBLIC libtint)
    # Defined exactly when the bundle packs WGSL, so a build without it never reaches the WebGPU
    # translation path.
    target_compile_definitions(shader_build_tool_core PRIVATE TGFX_SHADER_TOOL_HAS_TINT=1)
endif ()

# The standalone host build owns the clean bundle matrix. CTest drives the same C++ tool that
# generates a product build's bundle: every shape is generated twice from an empty directory, all
# five outputs are compared, and the independent C++ verifier accepts the first copy. No shell or
# scripting runtime sits between the test and the tool.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
    if (BUILD_TESTING)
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
                            COMMAND $<TARGET_FILE:shader_build_tool>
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
                        COMMAND $<TARGET_FILE:shader_build_tool>
                        --verify-bundle "${FIRST_DIR}/shader_library.bundle"
                        --expect-languages "${LANGUAGES}")
                set_tests_properties(${TEST_PREFIX}-verify PROPERTIES
                        FIXTURES_REQUIRED "${TEST_PREFIX}-first")
            endforeach ()
        endforeach ()
    endif ()
endif ()
