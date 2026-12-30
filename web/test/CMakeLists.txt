cmake_minimum_required(VERSION 3.13)
project(TGFXWebTest)

include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/check_emscripten.cmake)

set(CMAKE_CXX_STANDARD 17)
set(TGFX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "TGFX source tree")
get_filename_component(TGFX_SOURCE_DIR "${TGFX_SOURCE_DIR}" ABSOLUTE)
set(TGFX_REFERENCE_COMMIT "" CACHE STRING "Pinned main commit for reference generation")
if (TGFX_UPDATE_BASELINE)
    string(LENGTH "${TGFX_REFERENCE_COMMIT}" REFERENCE_COMMIT_LENGTH)
    if (NOT REFERENCE_COMMIT_LENGTH EQUAL 40 OR NOT TGFX_REFERENCE_COMMIT MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "Reference generation requires a pinned main commit from update_baseline.sh")
    endif ()
    get_filename_component(TOOLING_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." REALPATH)
    get_filename_component(REFERENCE_ROOT "${TGFX_SOURCE_DIR}" REALPATH)
    if (REFERENCE_ROOT STREQUAL TOOLING_ROOT)
        message(FATAL_ERROR "Reference generation requires an isolated main source tree")
    endif ()
endif ()

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
endif ()

# Enable dependent modules without setting TGFX_BUILD_TESTS, which would trigger the root
# CMakeLists to create native TGFXFullTest/UpdateBaseline targets that cannot compile for
# Emscripten.
set(TGFX_BUILD_SVG ON)
# TGFX_BUILD_PDF is disabled for now because tgfx has compilation issues on the web platform
# with the AdvancedTypefaceInfo type (WebTypeface.cpp). Enable it once those are fixed.
# set(TGFX_BUILD_PDF ON)
set(TGFX_BUILD_HELLO2D ON)
set(TGFX_USE_FREETYPE ON)
# Web platform only enables WEBP decode by default. Enable encode for baseline image generation.
set(TGFX_USE_WEBP_ENCODE ON)
set(TGFX_USE_JPEG_ENCODE ON)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
# Include vendor.cmake before add_subdirectory so that vendor variables (VENDOR_TOOLS_DIR,
# PLATFORM, ARCH, etc.) are set in this scope. The include_guard(GLOBAL) in vendor.cmake
# prevents it from running again inside the root CMakeLists.
include(${TGFX_SOURCE_DIR}/third_party/vendor_tools/vendor.cmake)
# vendor-build treats a symlinked entry path as a custom configuration entry point.
# Resolve the tool path so both vendor targets use their configured working directory.
get_filename_component(VENDOR_TOOLS_DIR "${VENDOR_TOOLS_DIR}" REALPATH)
# The root computes the languages it packs inside the scope add_subdirectory creates, so this scope
# never sees the variable and line 189 below would read an empty string. Name the section this
# backend assembles from here: a value defined before the subdirectory is authoritative there.
if (TGFX_USE_WEBGPU)
    set(TGFX_SHADER_LIBRARY_LANGUAGES "wgsl")
else ()
    set(TGFX_SHADER_LIBRARY_LANGUAGES "glsl")
endif ()
# Both verification and isolated reference builds use the selected source tree's test programs.
# Older reference checkouts ignore this flag and still provide their own embedded shaders.
set(TGFX_BUILD_TEST_PROGRAMS ON)
add_subdirectory(${TGFX_SOURCE_DIR} ./tgfx)

# Collect test sources (reuse existing tests)
file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/*.*)

# Exclude platform-specific directories
file(GLOB_RECURSE TEST_METAL_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/metal/*.*)
file(GLOB_RECURSE TEST_OPENGL_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/opengl/*.*)
file(GLOB_RECURSE TEST_VULKAN_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/vulkan/*.*)
file(GLOB_RECURSE TEST_D3D12_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/d3d12/*.*)
if (TEST_METAL_FILES)
    list(REMOVE_ITEM TEST_SOURCES ${TEST_METAL_FILES})
endif ()
if (TEST_OPENGL_FILES)
    list(REMOVE_ITEM TEST_SOURCES ${TEST_OPENGL_FILES})
endif ()
if (TEST_VULKAN_FILES)
    list(REMOVE_ITEM TEST_SOURCES ${TEST_VULKAN_FILES})
endif ()
if (TEST_D3D12_FILES)
    list(REMOVE_ITEM TEST_SOURCES ${TEST_D3D12_FILES})
endif ()

# Include backend-specific test sources
if (TGFX_USE_WEBGPU)
    file(GLOB_RECURSE TEST_WEBGL_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/webgl/*.*)
    if (TEST_WEBGL_FILES)
        list(REMOVE_ITEM TEST_SOURCES ${TEST_WEBGL_FILES})
    endif ()
    file(GLOB_RECURSE TEST_WEBGPU_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/webgpu/*.*)
    list(APPEND TEST_SOURCES ${TEST_WEBGPU_FILES})
else ()
    file(GLOB_RECURSE TEST_WEBGPU_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/webgpu/*.*)
    if (TEST_WEBGPU_FILES)
        list(REMOVE_ITEM TEST_SOURCES ${TEST_WEBGPU_FILES})
    endif ()
    file(GLOB_RECURSE TEST_WEBGL_FILES CONFIGURE_DEPENDS ${TGFX_SOURCE_DIR}/test/src/webgl/*.*)
    list(APPEND TEST_SOURCES ${TEST_WEBGL_FILES})
endif ()

# Exclude TestMain.cpp since web uses WebTestRunner.cpp as entry point
list(FILTER TEST_SOURCES EXCLUDE REGEX ".*/TestMain\\.cpp$")

# Exclude PDF tests since TGFX_BUILD_PDF is disabled on web
list(FILTER TEST_SOURCES EXCLUDE REGEX ".*/PDFExportTest\\.cpp$")

# Exclude hidden files (e.g., .DS_Store)
foreach (FILE_PATH ${TEST_SOURCES})
    get_filename_component(FILE_NAME "${FILE_PATH}" NAME_WE)
    if (NOT FILE_NAME)
        list(APPEND TEST_EXCLUDE_FILES ${FILE_PATH})
    endif ()
endforeach ()
if (TEST_EXCLUDE_FILES)
    list(REMOVE_ITEM TEST_SOURCES ${TEST_EXCLUDE_FILES})
endif ()

# Web test adapter sources
file(GLOB WEB_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

# Build Google Test and harfbuzz
add_vendor_target(test-vendor STATIC_VENDORS harfbuzz googletest CONFIG_DIR ${TGFX_SOURCE_DIR})
find_vendor_libraries(test-vendor STATIC TEST_VENDOR_LIBS)

# Use the selected source tree's test support. Older reference trees have none.
get_directory_property(TGFX_TEST_SUPPORT DIRECTORY "${TGFX_SOURCE_DIR}" DEFINITION TGFX_TEST_SUPPORT)
add_executable(tgfx-test ${TEST_SOURCES} ${WEB_TEST_SOURCES} ${TGFX_TEST_SUPPORT})
add_dependencies(tgfx-test test-vendor)
if (TARGET tgfx_test_effects)
    target_link_libraries(tgfx-test tgfx_test_effects)
endif ()
set_property(SOURCE
    ${TGFX_SOURCE_DIR}/test/src/ImageReaderTest.cpp
    ${TGFX_SOURCE_DIR}/test/src/ShaderLibraryBundleTest.cpp
    ${TGFX_SOURCE_DIR}/test/src/ProgramIRBuilderTest.cpp
    ${TGFX_SOURCE_DIR}/test/src/ProgramIRValidationTest.cpp
    ${TGFX_SOURCE_DIR}/test/src/ProgramCacheTest.cpp
    ${TGFX_SOURCE_DIR}/test/src/TiledTextureSamplingTest.cpp
    ${TGFX_SOURCE_DIR}/test/src/GPURenderTest.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS TGFX_TEST_ACCESS_PRIVATE)

# Generate HEAD file with current git commit hash for baseline versioning.
if (TGFX_UPDATE_BASELINE)
    set(HEAD_COMMIT "${TGFX_REFERENCE_COMMIT}")
else ()
    execute_process(COMMAND git rev-parse HEAD
        WORKING_DIRECTORY ${TGFX_SOURCE_DIR}
        OUTPUT_VARIABLE HEAD_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE)
endif ()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/HEAD "${HEAD_COMMIT}")

# Determine backend name for baseline cache directory.
if (TGFX_USE_WEBGPU)
    set(TGFX_BACKEND_NAME "webgpu")
else ()
    set(TGFX_BACKEND_NAME "webgl")
endif ()

# Reference caches are read-only inputs and must be provisioned independently of test output.
set(CACHE_DIR ${TGFX_SOURCE_DIR}/test/baseline/.cache/${TGFX_BACKEND_NAME})
set(PRELOAD_CACHE "")
if (NOT TGFX_UPDATE_BASELINE AND EXISTS ${CACHE_DIR}/md5.json AND EXISTS ${CACHE_DIR}/version.json)
    set(PRELOAD_CACHE
        "SHELL:--preload-file ${CACHE_DIR}/md5.json@/test/baseline/.cache/${TGFX_BACKEND_NAME}/md5.json"
        "SHELL:--preload-file ${CACHE_DIR}/version.json@/test/baseline/.cache/${TGFX_BACKEND_NAME}/version.json"
    )
    set_property(TARGET tgfx-test APPEND PROPERTY LINK_DEPENDS
        ${CACHE_DIR}/md5.json ${CACHE_DIR}/version.json)
elseif (NOT TGFX_UPDATE_BASELINE)
    message(WARNING "Baseline reference cache is incomplete at ${CACHE_DIR}/. "
        "Screenshot comparisons with missing references will fail. "
        "Run './update_baseline.sh USE_WEBGL' (or USE_WEBGPU) from the project root first.")
endif ()
set_property(TARGET tgfx-test APPEND PROPERTY LINK_DEPENDS
    ${TGFX_SOURCE_DIR}/test/baseline/version.json)

target_compile_options(tgfx-test PRIVATE
    -fno-rtti
    -fno-exceptions
    -fno-access-control
    -DEMSCRIPTEN_HAS_UNBOUND_TYPE_NAMES=0
)

if (TGFX_USE_WEBGPU)
    set(WEB_GRAPHICS_LINK_OPTIONS -sUSE_WEBGPU=1)
    set(WEB_EXPORTED_RUNTIME_METHODS "-sEXPORTED_RUNTIME_METHODS=['FS','ccall','cwrap','WebGPU']")
else ()
    set(WEB_GRAPHICS_LINK_OPTIONS -sMAX_WEBGL_VERSION=2)
    set(WEB_EXPORTED_RUNTIME_METHODS "-sEXPORTED_RUNTIME_METHODS=['FS','ccall','cwrap','GL']")
endif ()

# Asyncify enables synchronous C++ code to await JS Promises.
# Required for WebGPU buffer.mapAsync() which is fully async. Without Asyncify, readPixels() will
# timeout because the WASM busy-wait blocks the JS event loop preventing callbacks from firing.
# Only enabled for WebGPU builds. WebGL readPixels is synchronous and does not need Asyncify.
# Enabling Asyncify on WebGL causes function signature mismatch crashes in indirect calls.
if (TGFX_USE_WEBGPU)
    # Asyncify is needed to synchronously wait for WebGPU async buffer mapping.
    # The runtime library no longer links a shader compiler (shaderc/glslang/tint), so the
    # former ASYNCIFY_REMOVE list over those symbols is gone with them.
    set(ASYNCIFY_LINK_OPTIONS
        -sASYNCIFY=1
        -sASYNCIFY_STACK_SIZE=262144
    )
    set(ASYNCIFY_COMPILE_DEFS TGFX_USE_ASYNCIFY)
    target_compile_definitions(tgfx PUBLIC TGFX_USE_ASYNCIFY)
else ()
    set(ASYNCIFY_LINK_OPTIONS "")
    set(ASYNCIFY_COMPILE_DEFS "")
endif ()

target_compile_definitions(tgfx-test PRIVATE
    $<$<NOT:$<BOOL:${TGFX_USE_WEBGPU}>>:TGFX_TEST_BACKEND_GL>
    ${TGFX_DEFINES}
    $<$<NOT:$<BOOL:${TGFX_SKIP_GENERATE_BASELINE_IMAGES}>>:GENERATE_BASELINE_IMAGES>
    TGFX_BACKEND_NAME="${TGFX_BACKEND_NAME}"
    TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES="${TGFX_SHADER_LIBRARY_LANGUAGES}"
    TGFX_TEST_COMMIT="${HEAD_COMMIT}"
    $<$<BOOL:${TGFX_UPDATE_BASELINE}>:UPDATE_BASELINE>
    ${ASYNCIFY_COMPILE_DEFS}
)

target_link_options(tgfx-test PRIVATE
    -lembind
    -fno-rtti
    -DEMSCRIPTEN_HAS_UNBOUND_TYPE_NAMES=0
    -sWASM=1
    ${WEB_GRAPHICS_LINK_OPTIONS}
    ${ASYNCIFY_LINK_OPTIONS}
    -sALLOW_MEMORY_GROWTH=1
    -sINITIAL_MEMORY=256MB
    -sMAXIMUM_MEMORY=2GB
    -sSTACK_SIZE=1MB
    -sEXPORT_NAME='TGFXTest'
    -sEXPORTED_FUNCTIONS=['_RunAllTests','_RunTest','_GetTestConfiguration']
    ${WEB_EXPORTED_RUNTIME_METHODS}
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sENVIRONMENT=web,worker
    "SHELL:--preload-file ${TGFX_SOURCE_DIR}/resources@/resources"
    "SHELL:--preload-file ${TGFX_SOURCE_DIR}/test/baseline/version.json@/test/baseline/version.json"
    "SHELL:--preload-file ${CMAKE_CURRENT_BINARY_DIR}/HEAD@/test/baseline/.cache/${TGFX_BACKEND_NAME}/HEAD"
    ${PRELOAD_CACHE}
)

if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_options(tgfx-test PRIVATE -g3 -O0)
    target_link_options(tgfx-test PRIVATE
        -g3 -O0
        -gsource-map
        -sASSERTIONS=2
        -Wno-limited-postlink-optimizations
    )
else ()
    target_compile_options(tgfx-test PRIVATE -Oz)
    target_link_options(tgfx-test PRIVATE -Oz)
endif ()

set(TGFX_ROOT ${TGFX_SOURCE_DIR})

# Convert TGFX_INCLUDES from relative paths (relative to tgfx root) to absolute paths.
set(TGFX_ABS_INCLUDES)
foreach (INC ${TGFX_INCLUDES})
    if (IS_ABSOLUTE ${INC})
        list(APPEND TGFX_ABS_INCLUDES ${INC})
    else ()
        list(APPEND TGFX_ABS_INCLUDES ${TGFX_ROOT}/${INC})
    endif ()
endforeach ()

target_include_directories(tgfx-test PRIVATE
    ${TGFX_ROOT}/src
    ${TGFX_ROOT}/test/src
    ${TGFX_ROOT}/hello2d/include
    ${TGFX_ROOT}/third_party/json/include
    ${TGFX_ROOT}/third_party/harfbuzz/src
    ${TGFX_ROOT}/third_party/googletest/googletest
    ${TGFX_ROOT}/third_party/googletest/googletest/include
    ${TGFX_ABS_INCLUDES}
)

target_link_libraries(tgfx-test
    tgfx-hello2d
    tgfx
    ${TEST_VENDOR_LIBS}
)

# Embedded bundle objects are part of tgfx and are referenced by its registration chain.
# Do not link them a second time or force-load a companion archive.
