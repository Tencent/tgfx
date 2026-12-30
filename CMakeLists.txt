cmake_minimum_required(VERSION 3.13)
project(TGFX)

enable_testing()

if (APPLE)
    enable_language(OBJC OBJCXX)
endif ()

#set(CMAKE_VERBOSE_MAKEFILE ON)
# The source root the shared cmake modules and the shader tool project resolve their paths against.
set(TGFX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
include(./third_party/vendor_tools/vendor.cmake)
include(cmake/TgfxCompileOptions.cmake)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
cmake_policy(SET CMP0063 NEW)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

set(TGFX_VERSION "2.1.1")

# Options for building tgfx
option(TGFX_BUILD_SVG "Enable building the SVG module" OFF)
option(TGFX_BUILD_PDF "Enable building the PDF module" OFF)
option(TGFX_BUILD_LAYERS "Enable building the layers module" OFF)
option(TGFX_BUILD_HELLO2D "Enable building the tgfx-hello2d library for testing" OFF)
if (NOT DEFINED TGFX_SHADER_DUMP)
    # The dump hooks ship in a debug build, where a developer switches them on with an environment
    # variable; any other build leaves them out, so nothing in the binary can write shader files.
    # An explicit -DTGFX_SHADER_DUMP=... always wins.
    if (CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_TGFX_SHADER_DUMP_DEFAULT ON)
    else ()
        set(_TGFX_SHADER_DUMP_DEFAULT OFF)
    endif ()
endif ()
option(TGFX_SHADER_DUMP
       "Build the shader dump hooks that TGFX_DUMP_SHADERS / TGFX_DUMP_IR_DIR turn on"
       ${_TGFX_SHADER_DUMP_DEFAULT})
option(TGFX_OFFLINE
       "Skip the configure-time shaderc dependency sync -- an offline build runs the sync itself first" OFF)
option(TGFX_USE_OPENGL "Use OpenGL as the GPU backend" ON)
option(TGFX_USE_METAL "Use Metal as the GPU backend on Apple platforms" OFF)
option(TGFX_USE_D3D12 "Use D3D12 as the GPU backend on Windows" OFF)
option(TGFX_D3D12_USE_WARP "Force the D3D12 backend onto the WARP software rasterizer (CI only)" OFF)
option(TGFX_USE_WEBGPU "Use WebGPU as the GPU backend on web platform" OFF)
option(TGFX_USE_QT "Enable building with the Qt framework." OFF)
option(TGFX_USE_SWIFTSHADER "Enable building with the SwiftShader library" OFF)
option(TGFX_USE_ANGLE "Enable building with the ANGLE library" OFF)
option(TGFX_USE_VULKAN "Use Vulkan as the GPU backend" OFF)
option(TGFX_USE_TEXT_GAMMA_CORRECTION "Enable gamma correction when rendering text" OFF)
option(TGFX_ENABLE_STENCIL_COVER_PATH "Enable the stencil-and-cover GPU path renderer for non-antialiased fills" OFF)
option(TGFX_BUILD_WEBGPU_BUNDLE "Generate the WebGPU shader bundle in native builds" OFF)

# EMSCRIPTEN_PTHREADS can be set by vendor tools for building the wasm-mt architecture.
if (NOT WEB OR EMSCRIPTEN_PTHREADS)
    option(TGFX_USE_THREADS "Enable support for multithreaded rendering" ON)
endif ()

if (APPLE OR (WEB AND NOT TGFX_USE_THREADS))
    option(TGFX_USE_FREETYPE "Use Freetype as the vector backend" OFF)
else ()
    option(TGFX_USE_FREETYPE "Use Freetype as the vector backend" ON)
endif ()

if (IOS OR WEB)
    option(TGFX_USE_WEBP_DECODE "Enable embedded WEBP decoding support" ON)
elseif (NOT ANDROID AND NOT OHOS)
    option(TGFX_USE_PNG_DECODE "Enable embedded PNG decoding support" ON)
    option(TGFX_USE_PNG_ENCODE "Enable embedded PNG encoding support" ON)
    option(TGFX_USE_JPEG_DECODE "Enable embedded JPEG decoding support" ON)
    option(TGFX_USE_JPEG_ENCODE "Enable embedded JPEG encoding support" ON)
    option(TGFX_USE_WEBP_DECODE "Enable embedded WEBP decoding support" ON)
    option(TGFX_USE_WEBP_ENCODE "Enable embedded WEBP encoding support" ON)
endif ()

if (MACOS OR IOS)
    option(TGFX_BUILD_FRAMEWORK "Enable building framework" OFF)
else ()
    set(TGFX_BUILD_FRAMEWORK OFF)
endif ()


if ($ENV{CLION_IDE})
    set(CLION_IDE ON)
else ()
    set(CLION_IDE OFF)
endif ()
get_directory_property(HasParent PARENT_DIRECTORY)
if (MACOS AND CLION_IDE AND NOT HasParent)
    # CLion project needs test targets.
    option(TGFX_BUILD_TESTS "Enable building tgfx test targets" ON)
endif ()

if (TGFX_BUILD_SVG OR TGFX_BUILD_PDF)
    set(TGFX_USE_PNG_ENCODE ON)
    set(TGFX_USE_JPEG_DECODE ON)
endif ()

if (TGFX_BUILD_TESTS)
    set(TGFX_BUILD_SVG ON)
    set(TGFX_BUILD_PDF ON)
    set(TGFX_BUILD_HELLO2D ON)
    set(TGFX_USE_FREETYPE ON)
else ()
    set(TGFX_BUILD_TESTS OFF)
endif ()

if (TGFX_BUILD_HELLO2D)
    set(TGFX_BUILD_LAYERS ON)
endif ()

if (TGFX_USE_FREETYPE)
    # Freetype needs libpng
    set(TGFX_USE_PNG_DECODE ON)
endif ()

# Resolved before the backend checks below, which read CMAKE_OSX_DEPLOYMENT_TARGET to validate
# their own requirements and would otherwise see an empty value.
if (NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    if (DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET ${DEPLOYMENT_TARGET})
    elseif (MACOS)
        # Recent Apple toolchains reject the old 10.15/11.0 defaults: libc++ warns below 11.0
        # (-Werror makes it fatal) and the SDK refuses below 12.0 with the Xcode generator.
        set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0")
    elseif (IOS)
        # libc++ and the SDK both reject a deployment target below 15.0.
        set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0")
    endif ()
endif ()

# iOS 15.0 is the lowest target both Xcode 26 (iOS 15-26) and Xcode 27 (iOS 15-27) accept, and it
# already covers the Metal backend's own floor (MSL 2.3 needs iOS 14.0).
if (IOS AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "15.0")
    message(FATAL_ERROR "Building for iOS requires CMAKE_OSX_DEPLOYMENT_TARGET >= 15.0.")
endif ()

# OpenGL is the default. An explicit alternative replaces it, but two alternatives
# cannot share a runtime even when the shader library contains multiple languages.
unset(selected_alternative)
foreach (backend VULKAN D3D12 METAL WEBGPU)
    if (TGFX_USE_${backend})
        if (DEFINED selected_alternative)
            message(FATAL_ERROR "Conflicting GPU backends: ${selected_alternative} and ${backend}")
        endif ()
        set(selected_alternative ${backend})
        set(TGFX_USE_OPENGL OFF)
        set(TGFX_USE_QT OFF)
        set(TGFX_USE_ANGLE OFF)
        # Vulkan uses SwiftShader only to ship the ICD.
        if (NOT TGFX_USE_VULKAN)
            set(TGFX_USE_SWIFTSHADER OFF)
        endif ()
    endif ()
endforeach ()

if (TGFX_USE_VULKAN)
    if (NOT WIN32 AND NOT APPLE AND NOT OHOS AND NOT ANDROID)
        message(FATAL_ERROR "TGFX_USE_VULKAN is currently supported on Windows, macOS, OHOS and Android only.")
    endif ()
    set(TGFX_SELECTED_BACKEND Vulkan)
    set(TGFX_BACKEND_LANGUAGE spirv)
elseif (TGFX_USE_D3D12)
    if (NOT WIN32)
        message(FATAL_ERROR "TGFX_USE_D3D12 is only supported on Windows.")
    endif ()
    set(TGFX_SELECTED_BACKEND D3D12)
    set(TGFX_BACKEND_LANGUAGE hlsl)
elseif (TGFX_USE_METAL)
    if (NOT APPLE)
        message(FATAL_ERROR "TGFX_USE_METAL is only supported on Apple platforms.")
    endif ()
    set(TGFX_SELECTED_BACKEND Metal)
    set(TGFX_BACKEND_LANGUAGE msl)
elseif (TGFX_USE_WEBGPU)
    if (NOT WEB)
        message(FATAL_ERROR "TGFX_USE_WEBGPU is only supported on web platform.")
    endif ()
    set(TGFX_SELECTED_BACKEND WebGPU)
    set(TGFX_BACKEND_LANGUAGE wgsl)
else ()
    if (TGFX_USE_QT OR TGFX_USE_SWIFTSHADER OR TGFX_USE_ANGLE)
        set(TGFX_USE_OPENGL ON)
    elseif (NOT TGFX_USE_OPENGL)
        message(FATAL_ERROR "At least one GPU backend must be enabled.")
    endif ()
    set(TGFX_SELECTED_BACKEND OpenGL)
    set(TGFX_BACKEND_LANGUAGE glsl)
endif ()

if (TGFX_USE_OPENGL)
    if (TGFX_USE_QT)
        set(TGFX_USE_SWIFTSHADER OFF)
        set(TGFX_USE_ANGLE OFF)
    elseif (TGFX_USE_SWIFTSHADER)
        set(TGFX_USE_ANGLE OFF)
    endif ()
endif ()

message("TGFX_VERSION: ${TGFX_VERSION}")
message("TGFX_BUILD_SVG: ${TGFX_BUILD_SVG}")
message("TGFX_BUILD_PDF: ${TGFX_BUILD_PDF}")
message("TGFX_BUILD_LAYERS: ${TGFX_BUILD_LAYERS}")
message("TGFX_USE_OPENGL: ${TGFX_USE_OPENGL}")
message("TGFX_USE_METAL: ${TGFX_USE_METAL}")
message("TGFX_USE_VULKAN: ${TGFX_USE_VULKAN}")
message("TGFX_USE_D3D12: ${TGFX_USE_D3D12}")
message("TGFX_D3D12_USE_WARP: ${TGFX_D3D12_USE_WARP}")
message("TGFX_USE_WEBGPU: ${TGFX_USE_WEBGPU}")
message("TGFX_USE_QT: ${TGFX_USE_QT}")
message("TGFX_USE_SWIFTSHADER: ${TGFX_USE_SWIFTSHADER}")
message("TGFX_USE_ANGLE: ${TGFX_USE_ANGLE}")
message("TGFX_USE_THREADS: ${TGFX_USE_THREADS}")
message("TGFX_USE_FREETYPE: ${TGFX_USE_FREETYPE}")
message("TGFX_USE_PNG_DECODE: ${TGFX_USE_PNG_DECODE}")
message("TGFX_USE_PNG_ENCODE: ${TGFX_USE_PNG_ENCODE}")
message("TGFX_USE_JPEG_DECODE: ${TGFX_USE_JPEG_DECODE}")
message("TGFX_USE_JPEG_ENCODE: ${TGFX_USE_JPEG_ENCODE}")
message("TGFX_USE_WEBP_DECODE: ${TGFX_USE_WEBP_DECODE}")
message("TGFX_USE_WEBP_ENCODE: ${TGFX_USE_WEBP_ENCODE}")
message("TGFX_BUILD_TESTS: ${TGFX_BUILD_TESTS}")
message("TGFX_BUILD_FRAMEWORK: ${TGFX_BUILD_FRAMEWORK}")
message("TGFX_USE_TEXT_GAMMA_CORRECTION: ${TGFX_USE_TEXT_GAMMA_CORRECTION}")
message("TGFX_ENABLE_STENCIL_COVER_PATH: ${TGFX_ENABLE_STENCIL_COVER_PATH}")

file(GLOB_RECURSE TGFX_HEADERS include/*.h)
list(APPEND TGFX_FILES ${TGFX_HEADERS})
# collects tgfx common files.
file(GLOB_RECURSE SRC_FILES
        src/core/filters/*.*
        src/core/images/*.*
        src/core/shaders/*.*
        src/core/shapes/*.*
        src/core/utils/*.*
        src/gpu/ir/*.*
        src/gpu/precompiled/*.*
        src/gpu/ops/*.*
        src/gpu/emit/*.*
        src/gpu/processors/*.*
        src/gpu/proxies/*.*
        src/gpu/resources/*.*
        src/gpu/shaders/*.*
        src/gpu/tasks/*.*)
list(APPEND TGFX_FILES ${SRC_FILES})
file(GLOB PLATFORM_COMMON_FILES
        src/core/*.*
        src/gpu/*.*
        src/core/codecs/*.*
        src/core/vectors/*.*
        src/platform/*.*)
list(APPEND TGFX_FILES ${PLATFORM_COMMON_FILES})

# Native and web tests need the same cross-language printers. Compile only the missing
# implementations into the test executable, never into an unrelated runtime.
file(GLOB PRINTER_FILES src/gpu/printers/*.*)
set(TEXT_BUILDER "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/printers/TextProgramBuilder.cpp")
set(GLSL_PRINTER "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/glsl/GLSLPrinter.cpp")
set(IR_DUMP "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/dump/ProgramIRDump.cpp")
set(TGFX_TEST_SUPPORT ${PRINTER_FILES} ${GLSL_PRINTER} ${IR_DUMP}
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/webgpu/WGSLDialect.cpp")
list(REMOVE_ITEM TGFX_TEST_SUPPORT "${TEXT_BUILDER}")

if (TGFX_SHADER_DUMP)
    list(APPEND TGFX_FILES src/gpu/dump/ShaderDump.cpp ${IR_DUMP})
endif ()
if (NOT TGFX_USE_VULKAN)
    list(APPEND TGFX_FILES ${PRINTER_FILES})
elseif (TGFX_SHADER_DUMP)
    # The Vulkan dump prints bodies without assembling text programs.
    list(REMOVE_ITEM PRINTER_FILES "${TEXT_BUILDER}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/printers/ProgramAssembler.cpp")
    list(APPEND TGFX_FILES ${PRINTER_FILES})
endif ()
if (TGFX_USE_OPENGL OR (TGFX_USE_VULKAN AND TGFX_SHADER_DUMP))
    list(APPEND TGFX_FILES ${GLSL_PRINTER})
endif ()
if (TGFX_USE_VULKAN)
    # The SPIR-V stitching route belongs to the Vulkan backend alone: no other backend or runtime
    # layer references these sources, so a build without Vulkan does not compile them.
    file(GLOB_RECURSE SPIRV_FILES src/gpu/spirv/*.*)
    list(APPEND TGFX_FILES ${SPIRV_FILES})
endif ()

if (TGFX_BUILD_SVG)
    file(GLOB_RECURSE SVG_FILES
            src/svg/*.*)
    list(APPEND TGFX_FILES ${SVG_FILES})
endif ()

if (TGFX_BUILD_LAYERS)
    file(GLOB_RECURSE LAYERS_FILES
            src/layers/*.*)
    list(APPEND TGFX_FILES ${LAYERS_FILES})
endif ()

if (TGFX_BUILD_PDF)
    file(GLOB_RECURSE PDF_FILES
            src/pdf/*.*)
    list(APPEND TGFX_FILES ${PDF_FILES})
endif ()

tgfx_append_warning_options()

if (WIN32)
    list(APPEND TGFX_DEFINES NOMINMAX _USE_MATH_DEFINES)
endif ()

# Sets flags
if (CMAKE_BUILD_TYPE MATCHES "Debug")
    list(APPEND TGFX_DEFINES DEBUG)
    #set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address -fno-omit-frame-pointer -g -O1")
endif ()

if (TGFX_USE_PNG_DECODE)
    list(APPEND TGFX_DEFINES TGFX_USE_PNG_DECODE)
    set(TGFX_USE_PNG ON)
endif ()

if (TGFX_USE_PNG_ENCODE)
    list(APPEND TGFX_DEFINES TGFX_USE_PNG_ENCODE)
    set(TGFX_USE_PNG ON)
endif ()

if (TGFX_USE_JPEG_DECODE)
    list(APPEND TGFX_DEFINES TGFX_USE_JPEG_DECODE)
    set(TGFX_USE_JPEG ON)
endif ()

if (TGFX_USE_JPEG_ENCODE)
    list(APPEND TGFX_DEFINES TGFX_USE_JPEG_ENCODE)
    set(TGFX_USE_JPEG ON)
endif ()

if (TGFX_USE_WEBP_DECODE)
    list(APPEND TGFX_DEFINES TGFX_USE_WEBP_DECODE)
    set(TGFX_USE_WEBP ON)
endif ()

if (TGFX_USE_WEBP_ENCODE)
    list(APPEND TGFX_DEFINES TGFX_USE_WEBP_ENCODE)
    set(TGFX_USE_WEBP ON)
endif ()

if (TGFX_USE_JPEG)
    list(APPEND TGFX_STATIC_VENDORS libjpeg-turbo)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/core/codecs/jpeg/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    list(APPEND TGFX_INCLUDES third_party/out/libjpeg-turbo/${INCLUDE_ENTRY})
endif ()

if (TGFX_USE_WEBP)
    list(APPEND TGFX_STATIC_VENDORS libwebp)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/core/codecs/webp/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    list(APPEND TGFX_INCLUDES third_party/libwebp/src)
endif ()

# Prebuilt FreeType, libpng and zlib are provided as <NAME>_LIB and <NAME>_INCLUDE pairs.
foreach (EXTERNAL_LIB FREETYPE PNG ZLIB)
    if ((${EXTERNAL_LIB}_LIB AND NOT ${EXTERNAL_LIB}_INCLUDE) OR
        (${EXTERNAL_LIB}_INCLUDE AND NOT ${EXTERNAL_LIB}_LIB))
        message(FATAL_ERROR "${EXTERNAL_LIB}_LIB and ${EXTERNAL_LIB}_INCLUDE must be set together.")
    endif ()
endforeach ()
if ((PNG_LIB OR PNG_INCLUDE) AND NOT (ZLIB_LIB AND ZLIB_INCLUDE))
    message(FATAL_ERROR "PNG_LIB/PNG_INCLUDE require ZLIB_LIB and ZLIB_INCLUDE as well, "
            "because the built-in libpng is compiled against the built-in zlib headers.")
endif ()
if (TGFX_USE_PNG)
    set(TGFX_USE_ZLIB ON)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/core/codecs/png/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    if (PNG_LIB AND PNG_INCLUDE)
        # Prebuilt libpng static library and headers provided externally.
        # PNG_LIB: path to libpng.a
        # PNG_INCLUDE: path to libpng headers directory
        message("PNG_LIB: ${PNG_LIB}")
        message("PNG_INCLUDE: ${PNG_INCLUDE}")
        list(APPEND TGFX_INCLUDES ${PNG_INCLUDE})
        # Use TGFX_SHARED_LIBS to avoid embedding into the static libtgfx archive.
        list(APPEND TGFX_SHARED_LIBS ${PNG_LIB})
    else ()
        # Built-in libpng, compile from third_party.
        list(APPEND TGFX_STATIC_VENDORS libpng)
        list(APPEND TGFX_INCLUDES third_party/out/libpng/${INCLUDE_ENTRY})
    endif ()
endif ()

if (TGFX_BUILD_SVG OR TGFX_BUILD_PDF OR ANDROID)
    # SVG and PDF exports require glyphs to be convertible back to Unicode.
    # Android also needs this for COLRv1 emoji rendering via native API.
    list(APPEND TGFX_DEFINES TGFX_USE_GLYPH_TO_UNICODE)
    if (TGFX_BUILD_PDF)
        list(APPEND TGFX_DEFINES TGFX_USE_ADVANCED_TYPEFACE_PROPERTY)
        set(TGFX_USE_ZLIB ON)
    endif ()
endif ()

if (TGFX_USE_ZLIB)
    list(APPEND TGFX_DEFINES TGFX_USE_ZLIB)
    if (ZLIB_LIB AND ZLIB_INCLUDE)
        # Prebuilt zlib static library and headers provided externally.
        # ZLIB_LIB: path to libz.a
        # ZLIB_INCLUDE: path to zlib headers directory
        message("ZLIB_LIB: ${ZLIB_LIB}")
        message("ZLIB_INCLUDE: ${ZLIB_INCLUDE}")
        list(APPEND TGFX_INCLUDES ${ZLIB_INCLUDE})
        # Use TGFX_SHARED_LIBS to avoid embedding into the static libtgfx archive.
        list(APPEND TGFX_SHARED_LIBS ${ZLIB_LIB})
    else ()
        # Built-in zlib, compile from third_party.
        list(APPEND TGFX_STATIC_VENDORS zlib)
        list(APPEND TGFX_INCLUDES third_party/out/zlib/${INCLUDE_ENTRY})
    endif ()
endif ()

if (TGFX_USE_THREADS)
    list(APPEND TGFX_DEFINES TGFX_USE_THREADS)
endif ()

if (TGFX_ENABLE_STENCIL_COVER_PATH)
    list(APPEND TGFX_DEFINES TGFX_ENABLE_STENCIL_COVER_PATH)
endif ()

if (TGFX_USE_FREETYPE)
    list(APPEND TGFX_DEFINES TGFX_USE_FREETYPE)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/core/vectors/freetype/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    if (FREETYPE_LIB AND FREETYPE_INCLUDE)
        # Prebuilt FreeType static library and headers provided externally.
        # FREETYPE_LIB: path to libfreetype.a
        # FREETYPE_INCLUDE: path to FreeType headers directory
        # The external FreeType must be built like the built-in one (see vendor.json):
        # - PNG and zlib support enabled (FT_CONFIG_OPTION_USE_PNG / FT_CONFIG_OPTION_USE_ZLIB),
        #   otherwise PNG color glyphs (CBDT/sbix emoji fonts) fail to load at runtime.
        # - No HarfBuzz, Brotli or BZip2 dependency, otherwise libtgfx has new unresolved symbols.
        message("FREETYPE_LIB: ${FREETYPE_LIB}")
        message("FREETYPE_INCLUDE: ${FREETYPE_INCLUDE}")
        list(APPEND TGFX_INCLUDES ${FREETYPE_INCLUDE})
        # Use TGFX_SHARED_LIBS to avoid embedding into the static libtgfx archive.
        list(APPEND TGFX_SHARED_LIBS ${FREETYPE_LIB})
    else ()
        # Built-in FreeType, compile from third_party.
        list(APPEND TGFX_STATIC_VENDORS freetype)
        list(APPEND TGFX_INCLUDES third_party/freetype/include)
    endif ()
elseif (APPLE)
    # Uses CoreGraphics instead.
    list(APPEND TGFX_DEFINES TGFX_USE_CORE_GRAPHICS)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/core/vectors/coregraphics/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
endif ()

if (TGFX_USE_TEXT_GAMMA_CORRECTION)
    list(APPEND TGFX_DEFINES TGFX_USE_TEXT_GAMMA_CORRECTION)
endif ()

# Tint converts SPIR-V to WGSL for the shader_library_tool's WebGPU bundle generation only; the tool
# includes cmake/TgfxTint.cmake itself, and the runtime backends no longer link Tint.

if (TGFX_USE_VULKAN)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/gpu/vulkan/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    list(APPEND TGFX_DEFINES TGFX_USE_VULKAN VK_NO_PROTOTYPES)
    if (WIN32)
        list(APPEND TGFX_DEFINES VK_USE_PLATFORM_WIN32_KHR)
    elseif (ANDROID)
        list(APPEND TGFX_DEFINES VK_USE_PLATFORM_ANDROID_KHR)
    elseif (OHOS)
        list(APPEND TGFX_DEFINES VK_USE_PLATFORM_OHOS)
    endif ()

    # Vulkan-Headers (header-only)
    list(APPEND TGFX_INCLUDES third_party/Vulkan-Headers/include)

    # volk (compile volk.c directly, same pattern as lz4). The misleading-indentation warning
    # is suppressed because newer clang versions flag volk's generated code under -Werror.
    list(APPEND TGFX_INCLUDES third_party/volk)
    file(GLOB VOLK_FILES third_party/volk/volk.c)
    set_source_files_properties(${VOLK_FILES} PROPERTIES COMPILE_OPTIONS -Wno-misleading-indentation)
    list(APPEND TGFX_FILES ${VOLK_FILES})

    # VMA (header-only). Added as SYSTEM include later to suppress
    # nullability-extension warnings from vk_mem_alloc.h on Apple Clang.

elseif (TGFX_USE_OPENGL)
    file(GLOB GFX_PLATFORM_FILES src/gpu/opengl/*.* src/gpu/glsl/GLSLProgram.cpp)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
elseif (TGFX_USE_WEBGPU)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/gpu/webgpu/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    list(APPEND TGFX_DEFINES TGFX_USE_WEBGPU)
elseif (TGFX_USE_METAL)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/gpu/metal/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    find_library(Metal_LIBS Metal REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${Metal_LIBS})
    list(APPEND TGFX_DEFINES TGFX_USE_METAL)
elseif (TGFX_USE_D3D12)
    file(GLOB_RECURSE GFX_PLATFORM_FILES src/gpu/d3d12/*.* src/gpu/hlsl/*.*)
    list(APPEND TGFX_FILES ${GFX_PLATFORM_FILES})
    list(APPEND TGFX_DEFINES TGFX_USE_D3D12)
    if (TGFX_BUILD_TESTS)
        list(APPEND TGFX_DEFINES TGFX_D3D12_TEST_HOOKS)
    endif ()
    if (TGFX_D3D12_USE_WARP)
        # CI / headless opt-in: route DevicePool::Make() onto D3D12Device::MakeWarp() so the
        # tests run on the WARP software rasterizer instead of expecting a hardware GPU.
        list(APPEND TGFX_DEFINES TGFX_D3D12_USE_WARP)
    endif ()
endif ()

file(GLOB_RECURSE EGL_PLATFORM_FILES src/gpu/opengl/egl/*.*)

if (TGFX_USE_QT)
    set(CMAKE_AUTOMOC ON)
    # need to set the CMAKE_PREFIX_PATH to local QT installation path, for example :
    #set(CMAKE_PREFIX_PATH /Users/username/Qt/6.6.1/macos/lib/cmake)
    find_package(Qt6 REQUIRED COMPONENTS Core Widgets OpenGL Quick)
    if (Qt6_VERSION VERSION_LESS "6.2")
        message(FATAL_ERROR "Qt6 version 6.2 or higher is required. Found: ${Qt6_VERSION}")
    endif ()
    list(APPEND TGFX_SHARED_LIBS Qt6::Widgets Qt6::OpenGL
            Qt6::Quick)

    file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/qt/*.*)
    list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    if (MACOS)
        file(GLOB CGL_PLATFORM_FILES src/gpu/opengl/cgl/CGLHardwareTexture.mm)
        list(APPEND TGFX_FILES ${CGL_PLATFORM_FILES})
        # CGLHardwareTexture copies imported pixel buffers into GL_TEXTURE_2D (see
        # HardwareBufferTexturesAliasMemory).
        list(APPEND TGFX_DEFINES GL_SILENCE_DEPRECATION TGFX_HARDWARE_TEXTURE_COPIES)
        find_library(OpenGL_LIBS OpenGL REQUIRED)
        list(APPEND TGFX_SHARED_LIBS ${OpenGL_LIBS})
    endif ()
elseif (TGFX_USE_SWIFTSHADER)
    if (TGFX_USE_VULKAN)
        # Vulkan + SwiftShader: copy SwiftShader files to build directory. At runtime, the
        # autotest script renames vk_swiftshader to the platform Vulkan loader name (vulkan-1.dll
        # on Windows, libvulkan.dylib on macOS) so that volk loads it directly without requiring
        # a Vulkan SDK or ICD environment variables.
        file(GLOB VK_SWIFTSHADER_ICD_FILES
                vendor/swiftshader/${PLATFORM}/${ARCH}/vk_swiftshader*
                vendor/swiftshader/${PLATFORM}/${ARCH}/libvk_swiftshader*)
        if (VK_SWIFTSHADER_ICD_FILES)
            file(COPY ${VK_SWIFTSHADER_ICD_FILES} DESTINATION ${CMAKE_BINARY_DIR})
        endif ()
    else ()
        # OpenGL + SwiftShader: link EGL/GLES libraries as before.
        list(APPEND TGFX_INCLUDES vendor/swiftshader/include)
        # SwiftShader ships prebuilt binaries without a debug variant, so always use the release path.
        if (WIN32)
            file(GLOB SWIFTSHADER_LIBS vendor/swiftshader/${PLATFORM}/${ARCH}/*${CMAKE_STATIC_LIBRARY_SUFFIX})
        else ()
            file(GLOB SWIFTSHADER_LIBS vendor/swiftshader/${PLATFORM}/${ARCH}/*${CMAKE_SHARED_LIBRARY_SUFFIX})
        endif ()
        list(APPEND TGFX_SHARED_LIBS ${SWIFTSHADER_LIBS})
        list(APPEND TGFX_FILES ${EGL_PLATFORM_FILES})
        # Lets test sources detect the SwiftShader build (e.g. to skip desktop-only CGL cases).
        list(APPEND TGFX_DEFINES TGFX_USE_SWIFTSHADER)
        if (MACOS)
            # The GL deprecation silencing normally comes from the MACOS native-GL branch, which
            # this elseif chain bypasses; the CoreVideo/GL test sources still need it here.
            list(APPEND TGFX_DEFINES GL_SILENCE_DEPRECATION)
        endif ()
    endif ()
elseif (TGFX_USE_ANGLE)
    file(GLOB ANGLE_LIBS vendor/angle/${PLATFORM}/${ARCH}/*${CMAKE_STATIC_LIBRARY_SUFFIX})
    list(APPEND TGFX_STATIC_LIBS ${ANGLE_LIBS})
    list(APPEND TGFX_INCLUDES vendor/angle/include)
    list(APPEND TGFX_DEFINES TGFX_USE_ANGLE)
    file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/egl/*.*)
    list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
elseif (TGFX_USE_OPENGL)
    set(TGFX_USE_NATIVE_GL ON)
endif ()

list(APPEND TGFX_STATIC_VENDORS pathkit)
list(APPEND TGFX_INCLUDES third_party/pathkit)
list(APPEND TGFX_STATIC_VENDORS skcms)
list(APPEND TGFX_INCLUDES third_party/skcms)
list(APPEND TGFX_INCLUDES third_party/concurrentqueue)
list(APPEND TGFX_STATIC_VENDORS highway)
list(APPEND TGFX_INCLUDES third_party/highway)
if (TGFX_BUILD_SVG)
    list(APPEND TGFX_STATIC_VENDORS expat)
    list(APPEND TGFX_INCLUDES third_party/expat)
    if (WIN32)
        list(APPEND TGFX_DEFINES XML_STATIC)
    endif ()
endif ()
if (TGFX_BUILD_PDF)
    if (HARFBUZZ_LIB AND HARFBUZZ_SUBSET_LIB AND HARFBUZZ_INCLUDE)
        # Prebuilt HarfBuzz static libraries and headers provided externally.
        # HARFBUZZ_LIB: path to libharfbuzz.a
        # HARFBUZZ_SUBSET_LIB: path to libharfbuzz-subset.a
        # HARFBUZZ_INCLUDE: path to HarfBuzz headers directory
        message("HARFBUZZ_LIB: ${HARFBUZZ_LIB}")
        message("HARFBUZZ_SUBSET_LIB: ${HARFBUZZ_SUBSET_LIB}")
        message("HARFBUZZ_INCLUDE: ${HARFBUZZ_INCLUDE}")
        list(APPEND TGFX_INCLUDES ${HARFBUZZ_INCLUDE})
        # Use TGFX_SHARED_LIBS to avoid embedding into the static libtgfx archive.
        list(APPEND TGFX_SHARED_LIBS ${HARFBUZZ_LIB} ${HARFBUZZ_SUBSET_LIB})
    else ()
        # Built-in HarfBuzz, compile from third_party.
        list(APPEND TGFX_STATIC_VENDORS harfbuzz)
        list(APPEND TGFX_INCLUDES third_party/harfbuzz/src)
    endif ()
endif ()

if (WEB)
    file(GLOB_RECURSE PLATFORM_FILES src/platform/web/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})
    list(APPEND TGFX_DEFINES TGFX_BUILD_FOR_WEB TGFX_USE_FALLBACK_MD5)
    if (TGFX_USE_NATIVE_GL)
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/webgl/*.*)
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()
    list(APPEND TGFX_COMPILE_OPTIONS -fno-rtti -DEMSCRIPTEN_HAS_UNBOUND_TYPE_NAMES=0)
    if (TGFX_USE_WEBGPU)
        list(APPEND TGFX_COMPILE_OPTIONS "SHELL:-s USE_WEBGPU=1")
    endif ()
elseif (OHOS)
    find_library(PIXELMAP_NDK_LIB pixelmap_ndk.z)
    find_library(IMAGE_SOURCE_NDK_LIB image_source_ndk.z)
    find_library(PIXELMAP_LIB pixelmap)
    find_library(IMAGE_SOURCE_LIB image_source)
    find_library(ACE_NDK_LIB ace_ndk.z)
    find_library(HILOG_NDK_LIB hilog_ndk.z)
    find_library(ACE_NAPI_LIB ace_napi.z)
    find_library(NATIVE_BUFFER_LIB native_buffer)
    find_library(NATIVE_WINDOW_LIB native_window)
    list(APPEND TGFX_SHARED_LIBS ${PIXELMAP_NDK_LIB} ${IMAGE_SOURCE_NDK_LIB} ${PIXELMAP_LIB}
            ${IMAGE_SOURCE_LIB} ${ACE_NDK_LIB} ${HILOG_NDK_LIB} ${ACE_NAPI_LIB} ${NATIVE_BUFFER_LIB}
            ${NATIVE_WINDOW_LIB})
    file(GLOB_RECURSE PLATFORM_FILES src/platform/ohos/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})
    if (TGFX_USE_VULKAN)
        find_library(VULKAN_LIB vulkan)
        list(APPEND TGFX_SHARED_LIBS ${VULKAN_LIB})
    elseif (TGFX_USE_NATIVE_GL)
        find_library(EGL_LIB EGL)
        find_library(GLES_LIB GLESv3)
        list(APPEND TGFX_SHARED_LIBS ${EGL_LIB} ${GLES_LIB})
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/egl/*.*)
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()
elseif (IOS)
    # finds all required platform libraries.
    find_library(UIKit_LIBS UIKit REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${UIKit_LIBS})
    find_library(Foundation_LIBS Foundation REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${Foundation_LIBS})
    find_library(QuartzCore_LIBS QuartzCore REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${QuartzCore_LIBS})
    find_library(CoreGraphics_LIBS CoreGraphics REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${CoreGraphics_LIBS})
    find_library(CoreText_LIBS CoreText REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${CoreText_LIBS})
    find_library(CoreMedia_LIBS CoreMedia REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${CoreMedia_LIBS})
    find_library(ImageIO_LIBS ImageIO REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${ImageIO_LIBS})
    find_library(CORE_VIDEO CoreVideo)
    list(APPEND TGFX_SHARED_LIBS ${CORE_VIDEO})
    find_library(ICONV_LIBRARIES NAMES iconv libiconv libiconv-2 c)
    list(APPEND TGFX_SHARED_LIBS ${ICONV_LIBRARIES})

    file(GLOB_RECURSE PLATFORM_FILES src/platform/apple/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})

    if (TGFX_USE_NATIVE_GL)
        list(APPEND TGFX_DEFINES GLES_SILENCE_DEPRECATION)
        find_library(OpenGLES_LIBS OpenGLES REQUIRED)
        list(APPEND TGFX_SHARED_LIBS ${OpenGLES_LIBS})
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/eagl/*.*)
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()
elseif (MACOS)
    # finds all required platform libraries.
    find_library(APPLICATION_SERVICES_FRAMEWORK ApplicationServices REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${APPLICATION_SERVICES_FRAMEWORK})
    find_library(QUARTZ_CORE QuartzCore REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${QUARTZ_CORE})
    find_library(COCOA Cocoa REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${COCOA})
    find_library(FOUNDATION Foundation REQUIRED)
    list(APPEND TGFX_SHARED_LIBS ${FOUNDATION})
    find_library(ICONV_LIBRARIES NAMES iconv libiconv libiconv-2 c)
    list(APPEND TGFX_SHARED_LIBS ${ICONV_LIBRARIES})
    find_library(CORE_MEDIA CoreMedia)
    list(APPEND TGFX_SHARED_LIBS ${CORE_MEDIA})

    file(GLOB_RECURSE PLATFORM_FILES src/platform/apple/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})

    if (TGFX_USE_NATIVE_GL)
        # CGLHardwareTexture copies imported pixel buffers into GL_TEXTURE_2D (see
        # HardwareBufferTexturesAliasMemory).
        list(APPEND TGFX_DEFINES GL_SILENCE_DEPRECATION TGFX_HARDWARE_TEXTURE_COPIES)
        find_library(OpenGL_LIBS OpenGL REQUIRED)
        list(APPEND TGFX_SHARED_LIBS ${OpenGL_LIBS})
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/cgl/*.*)
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()

elseif (ANDROID)

    find_library(LOG_LIB log)
    list(APPEND TGFX_SHARED_LIBS ${LOG_LIB})
    find_library(ANDROID_LIB android)
    list(APPEND TGFX_SHARED_LIBS ${ANDROID_LIB})
    find_library(JNIGRAPHICS_LIB jnigraphics)
    list(APPEND TGFX_SHARED_LIBS ${JNIGRAPHICS_LIB})

    file(GLOB_RECURSE PLATFORM_FILES src/platform/android/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})

    if (TGFX_USE_VULKAN)
        # SurfaceTexture depends on GL and is not available in Vulkan mode.
        # Only exclude the internal implementation; SurfaceTextureReader.cpp is kept with a stub.
        list(FILTER TGFX_FILES EXCLUDE REGEX ".*/SurfaceTexture\\.(cpp|h)$")
        find_library(VULKAN_LIB vulkan)
        list(APPEND TGFX_SHARED_LIBS ${VULKAN_LIB})
    elseif (TGFX_USE_NATIVE_GL)
        find_library(GLESV2_LIB GLESv2)
        list(APPEND TGFX_SHARED_LIBS ${GLESV2_LIB})
        find_library(GLESV3_LIB GLESv3)
        list(APPEND TGFX_SHARED_LIBS ${GLESV3_LIB})
        find_library(EGL_LIB EGL)
        list(APPEND TGFX_SHARED_LIBS ${EGL_LIB})
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/egl/*.*)
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()

    # optimizes the output size
    list(APPEND TGFX_COMPILE_OPTIONS -ffunction-sections -fdata-sections -Os -fno-exceptions -fno-rtti)

elseif (WIN32)
    find_library(Bcrypt_LIB Bcrypt)
    list(APPEND TGFX_STATIC_LIBS ${Bcrypt_LIB})
    find_library(ws2_32_LIB ws2_32)
    list(APPEND TGFX_STATIC_LIBS ${ws2_32_LIB})
    find_library(DWrite_LIB DWrite)
    list(APPEND TGFX_STATIC_LIBS ${DWrite_LIB})
    find_library(WindowsCodecs_LIB windowscodecs)
    list(APPEND TGFX_STATIC_LIBS ${WindowsCodecs_LIB})
    find_library(Ole32_LIB Ole32)
    list(APPEND TGFX_STATIC_LIBS ${Ole32_LIB})

    file(GLOB_RECURSE PLATFORM_FILES src/platform/win/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})

    if (TGFX_USE_D3D12)
        find_library(D3D12_LIB d3d12)
        list(APPEND TGFX_STATIC_LIBS ${D3D12_LIB})
        find_library(DXGI_LIB dxgi)
        list(APPEND TGFX_STATIC_LIBS ${DXGI_LIB})
        # D3D12ShaderModule and D3D12MipmapGenerator compile HLSL and reflect cbuffer layouts at
        # runtime, so the d3dcompiler import library stays linked on this backend.
        find_library(D3DCOMPILER_LIB d3dcompiler)
        list(APPEND TGFX_STATIC_LIBS ${D3DCOMPILER_LIB})
        find_library(DCOMP_LIB dcomp)
        if (NOT DCOMP_LIB)
            message(FATAL_ERROR "DirectComposition library dcomp was not found")
        endif ()
        list(APPEND TGFX_STATIC_LIBS ${DCOMP_LIB})
    elseif (TGFX_USE_NATIVE_GL)
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/wgl/*.*)
        find_library(OPENGL_LIB opengl32)
        list(APPEND TGFX_STATIC_LIBS ${OPENGL_LIB})
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()
elseif (CMAKE_HOST_SYSTEM_NAME MATCHES "Linux")
    find_package(Threads)
    list(APPEND TGFX_SHARED_LIBS ${CMAKE_THREAD_LIBS_INIT})
    list(APPEND TGFX_SHARED_LIBS dl)
    list(APPEND TGFX_COMPILE_OPTIONS -fPIC -pthread)
    find_library(CRYPTO_LIB crypto)
    if (CRYPTO_LIB)
        list(APPEND TGFX_SHARED_LIBS ${CRYPTO_LIB})
    else ()
        list(APPEND TGFX_DEFINES TGFX_USE_FALLBACK_MD5)
    endif ()

    file(GLOB_RECURSE PLATFORM_FILES src/platform/mock/*.*)
    list(APPEND TGFX_FILES ${PLATFORM_FILES})

    if (TGFX_USE_NATIVE_GL)
        find_library(GLESV2_LIB GLESv2)
        list(APPEND TGFX_SHARED_LIBS ${GLESV2_LIB})
        find_library(EGL_LIB EGL)
        list(APPEND TGFX_SHARED_LIBS ${EGL_LIB})
        file(GLOB_RECURSE GPU_PLATFORM_FILES src/gpu/opengl/egl/*.*)
        list(APPEND TGFX_FILES ${GPU_PLATFORM_FILES})
    endif ()
endif ()

add_vendor_target(tgfx-vendor STATIC_VENDORS ${TGFX_STATIC_VENDORS} SHARED_VENDORS ${TGFX_SHARED_VENDORS}
        CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
find_vendor_libraries(tgfx-vendor STATIC TGFX_VENDOR_STATIC_LIBRARIES SHARED TGFX_VENDOR_SHARED_LIBRARIES)
list(APPEND TGFX_STATIC_LIBS ${TGFX_VENDOR_STATIC_LIBRARIES})
list(APPEND TGFX_SHARED_LIBS ${TGFX_VENDOR_SHARED_LIBRARIES})

if (HasParent)
    set(TGFX_STATIC_LIBS ${TGFX_STATIC_LIBS} PARENT_SCOPE)
    set(TGFX_SHARED_LIBS ${TGFX_SHARED_LIBS} PARENT_SCOPE)
    set(TGFX_DEFINES ${TGFX_DEFINES} PARENT_SCOPE)
endif ()

foreach (FILE_PATH ${TGFX_FILES})
    get_filename_component(FILE_NAME "${FILE_PATH}" NAME_WE)
    if (NOT FILE_NAME)
        list(APPEND TGFX_EXCLUDE_FILES ${FILE_PATH})
    endif ()
endforeach ()

if (TGFX_EXCLUDE_FILES)
    list(REMOVE_ITEM TGFX_FILES ${TGFX_EXCLUDE_FILES})
endif ()


list(REMOVE_ITEM TGFX_TEST_SUPPORT ${TGFX_FILES})

# Exactly one backend provides ProgramBuilder::finalizeProgram. Check its context and bundle
# against the same selection before emitting processors.
string(TOUPPER "${TGFX_BACKEND_LANGUAGE}" TGFX_PROGRAM_LANGUAGE)
set_property(SOURCE src/gpu/ProgramBuilder.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        TGFX_PROGRAM_BACKEND=${TGFX_SELECTED_BACKEND}
        TGFX_PROGRAM_NAME="${TGFX_SELECTED_BACKEND}"
        TGFX_PROGRAM_LANGUAGE=${TGFX_PROGRAM_LANGUAGE})
add_library(tgfx STATIC ${TGFX_FILES})
if (TGFX_SHADER_DUMP)
    # PUBLIC so a test that includes the header compiles against the same switch the library did.
    target_compile_definitions(tgfx PUBLIC TGFX_SHADER_DUMP=1)
endif ()
add_dependencies(tgfx tgfx-vendor)
target_compile_definitions(tgfx PRIVATE ${TGFX_DEFINES})
target_compile_options(tgfx PRIVATE ${TGFX_COMPILE_OPTIONS})
target_include_directories(tgfx PUBLIC include PRIVATE src)
target_include_directories(tgfx PRIVATE ${TGFX_INCLUDES})
if (TGFX_USE_VULKAN)
    target_include_directories(tgfx SYSTEM PRIVATE third_party/VulkanMemoryAllocator/include)
endif ()
merge_libraries_into(tgfx ${TGFX_STATIC_LIBS})
target_link_libraries(tgfx PUBLIC ${TGFX_SHARED_LIBS})
set_target_properties(tgfx PROPERTIES PREFIX "")

if (TGFX_BUILD_FRAMEWORK)
    set(TGFX_IDENTIFIER "org.tgfx")
    set_target_properties(tgfx PROPERTIES
            FRAMEWORK TRUE
            MACOSX_FRAMEWORK_IDENTIFIER ${TGFX_IDENTIFIER}
            MACOSX_FRAMEWORK_BUNDLE_VERSION ${TGFX_VERSION}
            MACOSX_FRAMEWORK_SHORT_VERSION_STRING ${TGFX_VERSION})
    set(CMAKE_XCODE_ATTRIBUTE_DEFINES_MODULE YES)
    set(CMAKE_XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER ${TGFX_IDENTIFIER})
    foreach (header ${TGFX_HEADERS})
        file(RELATIVE_PATH dir ${CMAKE_CURRENT_SOURCE_DIR}/include ${header})
        get_filename_component(dir "${dir}" DIRECTORY)
        if (dir)
            set(location "Headers/${dir}")
        else ()
            set(location "Headers")
        endif ()
        set_source_files_properties(${header} PROPERTIES MACOSX_PACKAGE_LOCATION "${location}")
    endforeach ()
endif ()


# --- Precompiled Shader Bundle generation and embedding ---
# This section builds shader_library_tool, generates the shader library bundle, and embeds it into
# libtgfx. It is independent of TGFX_BUILD_TESTS so that production builds also benefit from
# precompiled shaders. The bundle is the only source of shader text and modules: every build
# generates its own, and there is no runtime file lookup or published-bundle fallback.
#
# Where the bundle comes from. It is generated during the build by shader_library_tool, which reuses
# the stages it already compiled within one run and compiles the rest; a generation whose inputs
# did not change is skipped by the CMake stamp rule, not by the tool. The tool runs on the build host
# only. A cross build (Android, iOS, OHOS, Web) must not compile it with the target toolchain: the
# result is an Android or iOS executable that cannot run here, a wasm tool cannot shell out to
# host compilers, and the Android NDK builds without exceptions, which the tool needs. A cross
# build therefore builds it for the host on demand (tgfx_host_shader_tool below).
set(TGFX_SHADER_TOOL_FROM_HOST OFF)
if (CMAKE_CROSSCOMPILING)
  set(TGFX_SHADER_TOOL_FROM_HOST ON)
endif ()
if (NOT DEFINED TGFX_SHADER_LIBRARY_LANGUAGES)
  set(TGFX_SHADER_LIBRARY_LANGUAGES "${TGFX_BACKEND_LANGUAGE}")
elseif (NOT TGFX_SHADER_LIBRARY_LANGUAGES MATCHES "(^|,)${TGFX_BACKEND_LANGUAGE}(,|$)")
  message(FATAL_ERROR "TGFX_SHADER_LIBRARY_LANGUAGES=${TGFX_SHADER_LIBRARY_LANGUAGES} must include "
                      "${TGFX_BACKEND_LANGUAGE} for the selected backend.")
endif ()
if (TGFX_BUILD_WEBGPU_BUNDLE AND NOT TGFX_SHADER_LIBRARY_LANGUAGES MATCHES "(^|,)wgsl(,|$)")
  string(APPEND TGFX_SHADER_LIBRARY_LANGUAGES ",wgsl")
endif ()
# shaderc and SPIRV-Cross are the translation layer: a bundle that packs the GLSL section alone is
# raw text and needs neither. The tool's own test suite exercises every translator regardless of
# what this build packs, so a local test build keeps them.
option(TGFX_SHADER_TOOL_STRICT "Require shader compiler validation for GLSL-only builds" OFF)
set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR OFF)
if (TGFX_SHADER_TOOL_STRICT OR NOT TGFX_SHADER_LIBRARY_LANGUAGES STREQUAL "glsl")
  set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR ON)
endif ()
if (TGFX_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  set(TGFX_SHADER_TOOL_NEEDS_TRANSLATOR ON)
endif ()
# A host without vendored shaderc/SPIRV-Cross can still build the tool when no translated section
# is needed. Otherwise the configure stops with an explanation: every build generates its own
# bundle, there is no published-bundle fallback. The check runs automatically against the host
# platform vendor.json covers, so the stop happens at configure time instead of mid-build.
if (TGFX_SHADER_TOOL_NEEDS_TRANSLATOR AND
    NOT CMAKE_HOST_SYSTEM_NAME MATCHES "Darwin|Windows|Linux")
  message(FATAL_ERROR
          "This build needs a translated shader bundle, but shader_library_tool cannot be built on "
          "the host (${CMAKE_HOST_SYSTEM_NAME}): vendor.json vendors shaderc and SPIRV-Cross for "
          "mac, win and linux hosts only, and the tool runs on the build host alone. Build from "
          "one of those hosts, or keep TGFX_SHADER_LIBRARY_LANGUAGES at \"glsl\".")
endif ()
# The outer bundle container follows the target's existing zlib contract: a build that already
# links zlib stores one compressed payload, while a minimal build keeps the v3 bundle raw instead
# of acquiring a new runtime dependency.
if (NOT DEFINED TGFX_SHADER_BUNDLE_COMPRESSION)
  if (TGFX_USE_ZLIB)
    set(TGFX_SHADER_BUNDLE_COMPRESSION "zlib")
  else ()
    set(TGFX_SHADER_BUNDLE_COMPRESSION "none")
  endif ()
endif ()
if (TGFX_SHADER_BUNDLE_COMPRESSION STREQUAL "zlib" AND NOT TGFX_USE_ZLIB)
  message(FATAL_ERROR
          "TGFX_SHADER_BUNDLE_COMPRESSION=zlib requires this target to link zlib. Enable a zlib "
          "consumer or set TGFX_SHADER_BUNDLE_COMPRESSION=none.")
endif ()
if (TGFX_BUILD_TESTS)
  set(TGFX_BUILD_TEST_PROGRAMS ON)
endif ()
if (NOT CMAKE_CROSSCOMPILING)
  # The tool's targets live in tools/shader_library_tool/CMakeLists.txt, which is also configured
  # standalone by the host sub-build below. ShaderLibraryToolTest links shader_library_tool_core the
  # same way the executable does.
  add_subdirectory(tools/shader_library_tool)
endif ()

  # Ninja Multi-Config escapes the build-time ${CONFIGURATION} placeholder in include flags, so both
  # the include and the output directory resolve through the generator expression there. The other
  # multi-config generators expand the placeholder themselves and must keep one directory for both:
  # Xcode's per-configuration directory carries the SDK suffix (Release-iphoneos) while $<CONFIG>
  # resolves to Release alone, so the include would miss every generated header.
  set(TGFX_SHADER_BUNDLE_DIR "${CMAKE_BINARY_DIR}/generated/shaders/${CMAKE_CFG_INTDIR}")
  set(TGFX_SHADER_INCLUDE_DIR "${TGFX_SHADER_BUNDLE_DIR}")
  if (CMAKE_GENERATOR STREQUAL "Ninja Multi-Config" AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.20)
      set(TGFX_SHADER_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated/shaders/$<CONFIG>")
      set(TGFX_SHADER_BUNDLE_DIR "${TGFX_SHADER_INCLUDE_DIR}")
  endif ()
  # The in-tree tests compile the archive's own headers (OperatorManifest.h includes the generated
  # id header), so they need the directory even though the library keeps it private.
  list(APPEND TGFX_INCLUDES "${TGFX_SHADER_INCLUDE_DIR}")
  file(GLOB_RECURSE TGFX_SHADER_INPUT_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES false
          "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/shaders/glsl/fn/*.glsl"
          "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/shaders/glsl/geometry/*.glsl")
  # Show the original sources in IDEs without compiling them as standalone shaders.
  set_source_files_properties(${TGFX_SHADER_INPUT_FILES} PROPERTIES HEADER_FILE_ONLY TRUE)
  source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/shaders" PREFIX "Shaders"
          FILES ${TGFX_SHADER_INPUT_FILES})
  set(TGFX_SHADER_SOURCES ${TGFX_SHADER_INPUT_FILES})
  # The binding and naming constants ride in a regular header outside the shader directory: the
  # templates get their binding values injected from it, so a change must trigger a rebuild like
  # a shader-source change. The declaration headers need no glob: they are compiled into the
  # tool, so a change relinks it and the bundle rule depends on the tool binary.
  list(APPEND TGFX_SHADER_SOURCES
          "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/ShaderBindingContract.h")
  # The manifest struct the generated table initializes positionally: a field change must
  # regenerate the table, or it compiles against a stale layout.
  list(APPEND TGFX_SHADER_SOURCES
          "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/ir/OperatorManifest.h")
  if (TGFX_SHADER_TOOL_FROM_HOST)
    # Configures tools/shader_library_tool for the machine running the build, with no toolchain
    # file. Test builds also need shader_program_tool. The sub-build configures the tool's own
    # project, so it needs neither a tgfx backend nor any GPU library; it builds the tool's
    # dependencies (shaderc, SPIRV-Cross, tint) for the host, which replaces building them for
    # the target as a cross build used to do. Every build runs the sub-build, which does
    # nothing when the tool is current; a relinked tool changes the file below, and that
    # reruns the bundle generation that depends on it.
    include(ExternalProject)
    set(TGFX_HOST_TOOL_DIR "${CMAKE_BINARY_DIR}/host_shader_tool")
    set(TGFX_HOST_TOOL_BIN_DIR "${TGFX_HOST_TOOL_DIR}/bin")
    # CMAKE_HOST_EXECUTABLE_SUFFIX only exists in recent CMake releases. The host sub-build is
    # configured with this project's minimum, so derive the suffix from the host platform.
    if (CMAKE_HOST_WIN32)
        set(TGFX_HOST_EXE_SUFFIX ".exe")
    else ()
        set(TGFX_HOST_EXE_SUFFIX "")
    endif ()
    set(TGFX_SHADER_TOOL_COMMAND
            "${TGFX_HOST_TOOL_BIN_DIR}/shader_library_tool${TGFX_HOST_EXE_SUFFIX}")
    set(TGFX_HOST_GENERATOR "${CMAKE_GENERATOR}")
    set(TGFX_HOST_CMAKE_ARGS
            -DCMAKE_TOOLCHAIN_FILE:FILEPATH=
            -DCMAKE_BUILD_TYPE=Release
            -DTGFX_SHADER_TOOL_STRICT=${TGFX_SHADER_TOOL_STRICT}
            -DTGFX_SHADER_LIBRARY_LANGUAGES=${TGFX_SHADER_LIBRARY_LANGUAGES}
            -DTGFX_SHADER_BUNDLE_COMPRESSION=${TGFX_SHADER_BUNDLE_COMPRESSION}
            -DTGFX_OFFLINE=${TGFX_OFFLINE}
            # A multi-config host generator appends its configuration to the runtime output
            # directory. Pin every configuration to one directory the bundle rule can name.
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=${TGFX_HOST_TOOL_BIN_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE=${TGFX_HOST_TOOL_BIN_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG=${TGFX_HOST_TOOL_BIN_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO=${TGFX_HOST_TOOL_BIN_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL=${TGFX_HOST_TOOL_BIN_DIR})
    if (TGFX_HOST_GENERATOR MATCHES "Xcode")
        # An Xcode project would build for the target SDK; the tool needs the host's.
        set(TGFX_HOST_GENERATOR "Unix Makefiles")
    else ()
        # The outer make program belongs to the outer generator. A replaced generator has to
        # find its own: handing xcodebuild to a Makefiles build fails the compiler check.
        list(APPEND TGFX_HOST_CMAKE_ARGS -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM})
    endif ()
    if (APPLE)
        # An Xcode script phase exports the target's SDKROOT and deployment target, and CMake
        # seeds CMAKE_OSX_SYSROOT from SDKROOT. Left alone, the host tool is built against the
        # iPhoneOS SDK: it links fine, and macOS kills it the moment the bundle rule runs it.
        # Pin the host's SDK, version and architecture so the tool is a macOS binary.
        execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
                OUTPUT_VARIABLE TGFX_HOST_SDK_PATH OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
        if (TGFX_HOST_SDK_PATH)
            list(APPEND TGFX_HOST_CMAKE_ARGS -DCMAKE_OSX_SYSROOT=${TGFX_HOST_SDK_PATH})
        endif ()
        # CMAKE_HOST_SYSTEM_VERSION reports the Darwin version on macOS (24.6.0 for macOS 15.7),
        # which is not a valid -mmacosx-version-min value; sw_vers reports the macOS one.
        execute_process(COMMAND sw_vers -productVersion
                OUTPUT_VARIABLE TGFX_HOST_MACOS_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
        if (TGFX_HOST_MACOS_VERSION)
            list(APPEND TGFX_HOST_CMAKE_ARGS
                    -DCMAKE_OSX_DEPLOYMENT_TARGET=${TGFX_HOST_MACOS_VERSION})
        endif ()
        list(APPEND TGFX_HOST_CMAKE_ARGS
                -DCMAKE_OSX_ARCHITECTURES=${CMAKE_HOST_SYSTEM_PROCESSOR})
    endif ()
    set(TGFX_HOST_TOOL_TARGETS shader_library_tool)
    set(TGFX_HOST_TOOL_OUTPUTS "${TGFX_SHADER_TOOL_COMMAND}")
    list(APPEND TGFX_HOST_CMAKE_ARGS -DTGFX_BUILD_TEST_PROGRAMS=${TGFX_BUILD_TEST_PROGRAMS})
    if (TGFX_BUILD_TEST_PROGRAMS)
        set(TGFX_PROGRAM_TOOL_COMMAND "${TGFX_HOST_TOOL_BIN_DIR}/shader_program_tool${TGFX_HOST_EXE_SUFFIX}")
        list(APPEND TGFX_HOST_TOOL_TARGETS shader_program_tool)
        list(APPEND TGFX_HOST_TOOL_OUTPUTS "${TGFX_PROGRAM_TOOL_COMMAND}")
    endif ()
    # Scope the launchers to the host build. Vendor libraries configure their own CMake
    # projects during the build step, so they also need the launcher environment.
    set(TGFX_HOST_BUILD_PREFIX "")
    if (WEB AND NOT "$ENV{TGFX_HOST_CCACHE_DIR}" STREQUAL "")
        find_program(TGFX_HOST_CCACHE ccache NO_CMAKE_FIND_ROOT_PATH)
        if (TGFX_HOST_CCACHE)
            list(APPEND TGFX_HOST_CMAKE_ARGS
                    -DCMAKE_C_COMPILER_LAUNCHER=${TGFX_HOST_CCACHE}
                    -DCMAKE_CXX_COMPILER_LAUNCHER=${TGFX_HOST_CCACHE})
            set(TGFX_HOST_BUILD_PREFIX ${CMAKE_COMMAND} -E env
                    "CCACHE_DIR=$ENV{TGFX_HOST_CCACHE_DIR}"
                    CCACHE_MAXSIZE=256M CCACHE_COMPILERCHECK=content
                    "CMAKE_C_COMPILER_LAUNCHER=${TGFX_HOST_CCACHE}"
                    "CMAKE_CXX_COMPILER_LAUNCHER=${TGFX_HOST_CCACHE}")
        endif ()
    elseif (WEB AND TGFX_HOST_CCACHE)
        # A reused host build tree retains the launchers after the opt-in is removed.
        list(APPEND TGFX_HOST_CMAKE_ARGS -UCMAKE_C_COMPILER_LAUNCHER -UCMAKE_CXX_COMPILER_LAUNCHER)
        unset(TGFX_HOST_CCACHE CACHE)
    endif ()
    ExternalProject_Add(tgfx_host_shader_tool
            SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tools/shader_library_tool"
            BINARY_DIR "${TGFX_HOST_TOOL_DIR}"
            CMAKE_GENERATOR "${TGFX_HOST_GENERATOR}"
            CMAKE_ARGS ${TGFX_HOST_CMAKE_ARGS}
            BUILD_COMMAND ${TGFX_HOST_BUILD_PREFIX} ${CMAKE_COMMAND} --build "${TGFX_HOST_TOOL_DIR}"
                    --target ${TGFX_HOST_TOOL_TARGETS} --config Release
            INSTALL_COMMAND ""
            # The sub-build is the only thing that notices a tool-source change: ExternalProject
            # tracks no source files, so without this a stale tool would keep serving the old
            # bundle until the stamp was deleted by hand. It costs one no-op sub-build per run.
            BUILD_ALWAYS ON
            BUILD_BYPRODUCTS ${TGFX_HOST_TOOL_OUTPUTS})
    set(TGFX_SHADER_TOOL_DEPENDS tgfx_host_shader_tool "${TGFX_SHADER_TOOL_COMMAND}")
      else ()
          # The wrapper runs the tool through execute_process(), so it needs the resolved executable
          # path rather than the target name CMake would expand in a direct COMMAND position.
          set(TGFX_SHADER_TOOL_COMMAND "$<TARGET_FILE:shader_library_tool>")
          # The stamp rule needs the tool's binary FILE as a dependency, not just the target
          # name: a target-level dependency only orders the build, it does not re-stamp when the
          # tool relinks, so a tool change would keep serving the previous bundle until the
          # stamp was deleted by hand.
          set(TGFX_SHADER_TOOL_DEPENDS shader_library_tool "$<TARGET_FILE:shader_library_tool>")
      endif ()
  if (TGFX_BUILD_TEST_PROGRAMS)
      add_subdirectory(test/runtime_effects)
  endif ()
  # The shader library bundle: one file carrying the artifacts of every target language — the
  # operator sources the text backends concatenate and the linkable modules the SPIR-V backend
  # links. Packaging may keep only the sections its platform needs; every stage the runtime
  # builds is assembled from this file.
  set(TGFX_SHADER_LIBRARY_BUNDLE "${TGFX_SHADER_BUNDLE_DIR}/shader_library.bundle")
  set(TGFX_SHADER_BUNDLE_STAMP "${TGFX_SHADER_LIBRARY_BUNDLE}.stamp")
  set(TGFX_SHADER_GENERATED_HEADERS
          ${TGFX_SHADER_BUNDLE_DIR}/GeneratedOperatorIDs.h
          ${TGFX_SHADER_BUNDLE_DIR}/GeneratedOperatorManifest.h
          ${TGFX_SHADER_BUNDLE_DIR}/GeneratedOps.gen.h)
  set(TGFX_GENERATED_OPERATORS "${TGFX_SHADER_BUNDLE_DIR}/GeneratedOperatorManifest.cpp")
  set(TGFX_SHADER_BUNDLE_OUTPUTS ${TGFX_SHADER_LIBRARY_BUNDLE}
          ${TGFX_SHADER_GENERATED_HEADERS} ${TGFX_GENERATED_OPERATORS})
  string(REPLACE ";" "|" TGFX_SHADER_BUNDLE_OUTPUT_LIST "${TGFX_SHADER_BUNDLE_OUTPUTS}")
  # A source removal also changes the catalog, even if all remaining files are older.
  set(TGFX_SHADER_INPUT_LIST "${CMAKE_CURRENT_BINARY_DIR}/shader-library-inputs.txt")
  string(REPLACE ";" "\n" TGFX_SHADER_INPUT_LINES "${TGFX_SHADER_SOURCES}")
  file(GENERATE OUTPUT "${TGFX_SHADER_INPUT_LIST}" CONTENT "${TGFX_SHADER_INPUT_LINES}\n")
  # The bundle's content depends on the configuration as much as on its sources: another language,
  # compression or strictness rewrites it even when no source, tool or script changed. The stamp rule
  # lists this file as a dependency, so a reconfigure that changes one of them regenerates the
  # bundle instead of serving the previous one.
  set(TGFX_SHADER_CONFIG_FILE "${CMAKE_CURRENT_BINARY_DIR}/shader-library-config.txt")
  file(GENERATE OUTPUT "${TGFX_SHADER_CONFIG_FILE}"
          CONTENT "LANGUAGES=${TGFX_SHADER_LIBRARY_LANGUAGES}\nCOMPRESSION=${TGFX_SHADER_BUNDLE_COMPRESSION}\nSTRICT=${TGFX_SHADER_TOOL_STRICT}\n")
  set(TGFX_GENERATE_BUNDLE
                  -DSTRICT=${TGFX_SHADER_TOOL_STRICT}
                  -DTOOL=${TGFX_SHADER_TOOL_COMMAND}
                  -DSHADER_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/shaders/glsl
                  -DBUNDLE=${TGFX_SHADER_LIBRARY_BUNDLE}
                  -DLANGUAGES=${TGFX_SHADER_LIBRARY_LANGUAGES}
                  -DCOMPRESSION=${TGFX_SHADER_BUNDLE_COMPRESSION}
                  -DSTAMP=${TGFX_SHADER_BUNDLE_STAMP}
                  -DCONFIG_FILE=${TGFX_SHADER_CONFIG_FILE}
                  -DEXPECTED_OUTPUTS=${TGFX_SHADER_BUNDLE_OUTPUT_LIST}
                  -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateShaderLibraryBundle.cmake)
  add_custom_command(
          OUTPUT ${TGFX_SHADER_BUNDLE_STAMP}
          BYPRODUCTS ${TGFX_SHADER_BUNDLE_OUTPUTS}
          COMMAND ${CMAKE_COMMAND} -E make_directory "${TGFX_SHADER_BUNDLE_DIR}"
          COMMAND ${CMAKE_COMMAND} ${TGFX_GENERATE_BUNDLE}
          DEPENDS ${TGFX_SHADER_TOOL_DEPENDS} ${TGFX_SHADER_SOURCES} ${TGFX_SHADER_INPUT_LIST}
                  ${TGFX_SHADER_CONFIG_FILE}
                  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateShaderLibraryBundle.cmake"
          COMMENT "Generating the shader library bundle (${TGFX_SHADER_LIBRARY_LANGUAGES})"
          VERBATIM)
  # Make touches every secondary OUTPUT, even an unchanged header. Use byproducts and
  # check for manually removed files after the stamp rule on generators without restat.
  if(CMAKE_GENERATOR MATCHES "Makefiles")
      add_custom_target(shader_library_bundle
              COMMAND ${CMAKE_COMMAND} -DCHECK_INPUTS=${TGFX_SHADER_INPUT_LIST}
                      ${TGFX_GENERATE_BUNDLE}
              DEPENDS ${TGFX_SHADER_BUNDLE_STAMP} VERBATIM)
  else()
      add_custom_target(shader_library_bundle DEPENDS ${TGFX_SHADER_BUNDLE_STAMP})
  endif()
  add_dependencies(tgfx shader_library_bundle)
  # The generated operator ids are included by the archive's own sources alone (OperatorManifest.h
  # and the processor glue); nothing under include/ reaches them, so the directory stays a private
  # build include path instead of an absolute path leaking into the interface.
  target_include_directories(tgfx PRIVATE "${TGFX_SHADER_INCLUDE_DIR}")

  # Embed the single bundle as bytes. The generated source is the only bridge into the library;
  # no runtime file lookup, and a platform package can ship a trimmed bundle by dropping the
  # sections it does not use.
  set(TGFX_SHADER_LIBRARY_DATA "${TGFX_SHADER_BUNDLE_DIR}/ShaderLibraryBundleData.cpp")
  add_custom_command(
          OUTPUT ${TGFX_SHADER_LIBRARY_DATA}
          COMMAND ${CMAKE_COMMAND}
                  -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShaderLibraryBundleToCpp.cmake"
                  ${TGFX_SHADER_LIBRARY_BUNDLE} ${TGFX_SHADER_LIBRARY_DATA}
          DEPENDS ${TGFX_SHADER_BUNDLE_STAMP}
                  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShaderLibraryBundleToCpp.cmake"
          COMMENT "Embedding the shader library bundle")
  target_sources(tgfx PRIVATE ${TGFX_SHADER_LIBRARY_DATA})
  set_source_files_properties(${TGFX_SHADER_LIBRARY_DATA} PROPERTIES GENERATED TRUE)
  # A documented escape hatch for a bundle that looks stale: drop every generated artifact and
  # rebuild the rule from scratch. A normal build never needs it — the dependency list above covers
  # the tool, the shader sources and the conversion script.
  add_custom_target(shader_library_bundle_force
          COMMAND ${CMAKE_COMMAND} -E remove -f ${TGFX_SHADER_BUNDLE_STAMP}
                  ${TGFX_SHADER_BUNDLE_OUTPUTS} ${TGFX_SHADER_LIBRARY_DATA}
          COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG>
                  --target shader_library_bundle
          COMMENT "Regenerating the shader library bundle from scratch"
          VERBATIM)

  # The typed operator glue the migrated processors call (Emit / upload). Generated beside the
  # bundle by the same tool run; the include path above already covers the bundle directory.
  set_source_files_properties(${TGFX_GENERATED_OPERATORS} ${TGFX_SHADER_GENERATED_HEADERS}
          PROPERTIES GENERATED TRUE)
  target_sources(tgfx PRIVATE ${TGFX_SHADER_INPUT_FILES} ${TGFX_SHADER_GENERATED_HEADERS}
          ${TGFX_GENERATED_OPERATORS})


if (TGFX_BUILD_HELLO2D)
    file(GLOB_RECURSE DRAWER_FILES hello2d/src/*.*)
    add_library(tgfx-hello2d STATIC ${DRAWER_FILES})
    set_target_properties(tgfx-hello2d PROPERTIES PREFIX "")
    target_compile_definitions(tgfx-hello2d PRIVATE ${TGFX_DEFINES})
    target_compile_options(tgfx-hello2d PRIVATE ${TGFX_COMPILE_OPTIONS})
    target_include_directories(tgfx-hello2d PUBLIC hello2d/include PRIVATE include hello2d/src)
    target_link_libraries(tgfx-hello2d)
endif ()

if (TGFX_BUILD_TESTS)
    string(TOLOWER "${TGFX_SELECTED_BACKEND}" TGFX_BACKEND_NAME)
    if (TGFX_USE_SWIFTSHADER)
        string(APPEND TGFX_BACKEND_NAME "-swiftshader")
    elseif (TGFX_USE_D3D12 AND TGFX_D3D12_USE_WARP)
        string(APPEND TGFX_BACKEND_NAME "-warp")
    endif ()
    if (TGFX_USE_OPENGL)
        list(APPEND TGFX_TEST_DEFINES TGFX_TEST_BACKEND_GL)
    endif ()

    set(CACHE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/test/baseline/.cache/${TGFX_BACKEND_NAME})
    file(MAKE_DIRECTORY ${CACHE_DIR})
    execute_process(COMMAND git rev-parse --short HEAD OUTPUT_VARIABLE HEAD_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE)
    file(WRITE ${CACHE_DIR}/HEAD "${HEAD_COMMIT}")
    if (NOT TGFX_SKIP_BASELINE_CHECK)
        set(CacheVersionFile ${CACHE_DIR}/version.json)
        if (EXISTS ${CacheVersionFile})
            execute_process(COMMAND git diff -G. --name-only origin/main:test/baseline/version.json ${CacheVersionFile} OUTPUT_VARIABLE HAS_DIFF)
        else ()
            set(HAS_DIFF ON)
        endif ()
        if (HAS_DIFF)
            string(REPLACE "-" "_" BACKEND_ARG_NAME "${TGFX_BACKEND_NAME}")
            string(TOUPPER "${BACKEND_ARG_NAME}" BACKEND_ARG_NAME)
            message(WARNING "The local md5 cache for '${TGFX_BACKEND_NAME}' is out of date! Please run './update_baseline.sh USE_${BACKEND_ARG_NAME}' to regenerate the cache.")
        endif ()
    endif ()

    file(GLOB_RECURSE TGFX_TEST_FILES test/src/*.*)

    if (TGFX_USE_METAL)
        file(GLOB_RECURSE TGFX_TEST_OPENGL_FILES test/src/opengl/*.*)
        list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_OPENGL_FILES})
        file(GLOB_RECURSE TGFX_TEST_VULKAN_FILES test/src/vulkan/*.*)
        if (TGFX_TEST_VULKAN_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_VULKAN_FILES})
        endif ()
        file(GLOB_RECURSE TGFX_TEST_D3D12_FILES test/src/d3d12/*.*)
        if (TGFX_TEST_D3D12_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_D3D12_FILES})
        endif ()
    elseif (TGFX_USE_VULKAN)
        file(GLOB_RECURSE TGFX_TEST_OPENGL_FILES test/src/opengl/*.*)
        if (TGFX_TEST_OPENGL_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_OPENGL_FILES})
        endif ()
        file(GLOB_RECURSE TGFX_TEST_METAL_FILES test/src/metal/*.*)
        if (TGFX_TEST_METAL_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_METAL_FILES})
        endif ()
        file(GLOB_RECURSE TGFX_TEST_D3D12_FILES test/src/d3d12/*.*)
        if (TGFX_TEST_D3D12_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_D3D12_FILES})
        endif ()
    elseif (TGFX_USE_D3D12)
        file(GLOB_RECURSE TGFX_TEST_OPENGL_FILES test/src/opengl/*.*)
        if (TGFX_TEST_OPENGL_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_OPENGL_FILES})
        endif ()
        file(GLOB_RECURSE TGFX_TEST_METAL_FILES test/src/metal/*.*)
        if (TGFX_TEST_METAL_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_METAL_FILES})
        endif ()
        file(GLOB_RECURSE TGFX_TEST_VULKAN_FILES test/src/vulkan/*.*)
        if (TGFX_TEST_VULKAN_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_VULKAN_FILES})
        endif ()
    else ()
        file(GLOB_RECURSE TGFX_TEST_METAL_FILES test/src/metal/*.*)
        list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_METAL_FILES})
        file(GLOB_RECURSE TGFX_TEST_VULKAN_FILES test/src/vulkan/*.*)
        if (TGFX_TEST_VULKAN_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_VULKAN_FILES})
        endif ()
        file(GLOB_RECURSE TGFX_TEST_D3D12_FILES test/src/d3d12/*.*)
        if (TGFX_TEST_D3D12_FILES)
            list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_D3D12_FILES})
        endif ()
    endif ()

    file(GLOB_RECURSE TGFX_TEST_WEBGL_FILES test/src/webgl/*.*)
    if (TGFX_TEST_WEBGL_FILES)
        list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_WEBGL_FILES})
    endif ()

    file(GLOB_RECURSE TGFX_TEST_WEBGPU_FILES test/src/webgpu/*.*)
    if (TGFX_TEST_WEBGPU_FILES)
        list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_WEBGPU_FILES})
    endif ()

    list(APPEND TGFX_TEST_FILES ${TGFX_TEST_SUPPORT})

    list(APPEND TGFX_TEST_LIBS tgfx-hello2d tgfx ${TGFX_SHARED_LIBS})
    # Bundle objects reside in tgfx itself; tests use the same registration chain as consumers,
    # without explicit bundle linking or whole-archive options.
    list(APPEND TGFX_TEST_INCLUDES src test/src hello2d/include third_party/json/include)
    if (TGFX_USE_ZLIB)
        if (ZLIB_INCLUDE)
            list(APPEND TGFX_TEST_INCLUDES ${ZLIB_INCLUDE})
        else ()
            list(APPEND TGFX_TEST_INCLUDES third_party/out/zlib/${INCLUDE_ENTRY})
        endif ()
    endif ()

    add_vendor_target(test-vendor STATIC_VENDORS googletest
            CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    find_vendor_libraries(test-vendor STATIC TEST_VENDOR_STATIC_LIBRARIES)
    list(APPEND TGFX_TEST_LIBS ${TEST_VENDOR_STATIC_LIBRARIES})
    set(GTEST_INCLUDES
            third_party/googletest/googletest
            third_party/googletest/googletest/include)
    list(APPEND TGFX_TEST_INCLUDES ${GTEST_INCLUDES})

    list(APPEND TGFX_TEST_COMPILE_OPTIONS ${TGFX_COMPILE_OPTIONS})
    if (NOT MSVC)
        list(APPEND TGFX_TEST_COMPILE_OPTIONS -fno-access-control)
        list(APPEND TGFX_TEST_DEFINES TGFX_TEST_ACCESS_PRIVATE)
    endif ()
    list(APPEND TGFX_TEST_DEFINES ${TGFX_DEFINES} TGFX_BACKEND_NAME="${TGFX_BACKEND_NAME}"
            TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES="${TGFX_SHADER_LIBRARY_LANGUAGES}")

    foreach (FILE_PATH ${TGFX_TEST_FILES})
        get_filename_component(FILE_NAME "${FILE_PATH}" NAME_WE)
        if (NOT FILE_NAME)
            list(APPEND TGFX_TEST_EXCLUDE_FILES ${FILE_PATH})
        endif ()
    endforeach ()

    if (TGFX_TEST_EXCLUDE_FILES)
        list(REMOVE_ITEM TGFX_TEST_FILES ${TGFX_TEST_EXCLUDE_FILES})
    endif ()

    list(APPEND TGFX_BASELINE_DEFINES ${TGFX_TEST_DEFINES} UPDATE_BASELINE)
    if (NOT TGFX_SKIP_GENERATE_BASELINE_IMAGES)
        list(APPEND TGFX_BASELINE_DEFINES GENERATE_BASELINE_IMAGES)
    endif ()

    set(TEST_TARGET_SUFFIX "${TGFX_SELECTED_BACKEND}")

    # used to update the local md5 data for baseline testing and generate baseline images to the
    # out/ directory. each image has a "_base" suffix.
    add_executable(UpdateBaseline_${TEST_TARGET_SUFFIX} ${TGFX_TEST_FILES})
    add_dependencies(UpdateBaseline_${TEST_TARGET_SUFFIX} test-vendor)
    target_include_directories(UpdateBaseline_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_INCLUDES})
    target_include_directories(UpdateBaseline_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_INCLUDES})
    target_compile_definitions(UpdateBaseline_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_BASELINE_DEFINES})
    target_compile_options(UpdateBaseline_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_COMPILE_OPTIONS})
    target_link_options(UpdateBaseline_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_LINK_OPTIONS})
    target_link_libraries(UpdateBaseline_${TEST_TARGET_SUFFIX} tgfx_test_effects ${TGFX_TEST_LIBS})

    add_executable(TGFXFullTest_${TEST_TARGET_SUFFIX} ${TGFX_TEST_FILES})
    add_dependencies(TGFXFullTest_${TEST_TARGET_SUFFIX} test-vendor)
    target_compile_definitions(TGFXFullTest_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_DEFINES})
    target_compile_options(TGFXFullTest_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_COMPILE_OPTIONS})
    target_include_directories(TGFXFullTest_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_INCLUDES})
    target_include_directories(TGFXFullTest_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_INCLUDES})
    target_link_options(TGFXFullTest_${TEST_TARGET_SUFFIX} PRIVATE ${TGFX_TEST_LINK_OPTIONS})
    target_link_libraries(TGFXFullTest_${TEST_TARGET_SUFFIX} tgfx_test_effects ${TGFX_TEST_LIBS})

    # Unit tests of shader_library_tool. They need no GPU and no baseline environment, so they have
    # their own main and live outside test/src, which TGFXFullTest globs.
    if (TARGET shader_library_tool_core)
        file(GLOB_RECURSE SHADER_TOOL_TEST_FILES CONFIGURE_DEPENDS test/shader_tool/*.cpp)
        add_executable(ShaderLibraryToolTest ${SHADER_TOOL_TEST_FILES})
        add_dependencies(ShaderLibraryToolTest test-vendor)
        target_compile_definitions(ShaderLibraryToolTest PRIVATE
                TGFX_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_compile_options(ShaderLibraryToolTest PRIVATE ${TGFX_COMPILE_OPTIONS})
        target_include_directories(ShaderLibraryToolTest PRIVATE ${GTEST_INCLUDES} test/shader_tool)
        target_link_libraries(ShaderLibraryToolTest PRIVATE shader_library_tool_core
                ${TEST_VENDOR_STATIC_LIBRARIES})
        add_test(NAME ShaderLibraryToolTest COMMAND ShaderLibraryToolTest)
    endif ()
endif ()

# Export TGFX_INCLUDES to the parent scope for external test targets (e.g., web/test).
if (NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(TGFX_INCLUDES "${TGFX_INCLUDES}" PARENT_SCOPE)
endif ()
