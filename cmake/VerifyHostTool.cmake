################################################/
#
#  Tencent is pleased to support the open source community by making tgfx available.
#
#  Copyright (C) 2026 Tencent. All rights reserved.
#
#  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
#  in compliance with the License. You may obtain a copy of the License at
#
#      https://opensource.org/licenses/BSD-3-Clause
#
#  unless required by applicable law or agreed to in writing, software distributed under the
#  license is distributed on an "as is" basis, without warranties or conditions of any kind,
#  either express or implied. see the license for the specific language governing permissions
#  and limitations under the license.
#
################################################/
# Script mode (cmake -DTOOL=<path> -P VerifyHostTool.cmake): fails when the host shader tool is not
# a binary for the build host. A cross build's host sub-build runs inside the target's build
# environment, where an inherited SDKROOT or toolchain silently turns the "host" tool into a target
# binary; the bundle rule then kills it or fails to execute it, which reads as an unrelated failure.
# Check the host format first. When EXPECTED is set, also run the tool and match its version.
#
# The format each host expects:
#   macOS    Thin 64-bit or universal Mach-O, then the host slice's LC_BUILD_VERSION
#            platform must be 1 (macOS); 2 = iOS, 3 = tvOS, 4 = watchOS, 6 = Mac Catalyst.
#   Windows  PE ("MZ", 4d5a)
#   Linux    ELF (7f454c46)
if (NOT DEFINED TOOL)
    message(FATAL_ERROR "VerifyHostTool.cmake requires a host shader tool path")
endif ()

file(READ "${TOOL}" HEADER LIMIT 4 HEX)
if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    if (NOT HEADER MATCHES "^(cffaedfe|feedfacf|cafebabe|bebafeca|cafebabf|bfbafeca)$")
        message(FATAL_ERROR
                "${TOOL} is not a macOS host binary: the host sub-build picked up the target SDK. "
                "Pin CMAKE_OSX_SYSROOT, CMAKE_OSX_DEPLOYMENT_TARGET and CMAKE_OSX_ARCHITECTURES to the "
                "host's values in the host shader tool sub-build.")
    endif ()
    # otool selects the native architecture by default for a universal executable.
    execute_process(COMMAND otool -l "${TOOL}" OUTPUT_VARIABLE OTOOL_OUTPUT RESULT_VARIABLE OTOOL_RESULT)
    if (NOT OTOOL_RESULT EQUAL 0 OR NOT OTOOL_OUTPUT MATCHES "platform 1([^0-9]|$)")
        message(FATAL_ERROR
                "${TOOL} is not a macOS host binary: the host sub-build picked up the target SDK. "
                "Pin CMAKE_OSX_SYSROOT, CMAKE_OSX_DEPLOYMENT_TARGET and CMAKE_OSX_ARCHITECTURES to the "
                "host's values in the host shader tool sub-build.")
    endif ()
elseif (WIN32)
    if (NOT HEADER MATCHES "^4d5a")
        message(FATAL_ERROR
                "${TOOL} is not a Windows host binary: the host sub-build picked up the target "
                "toolchain. Configure the host shader tool sub-build with the host compiler.")
    endif ()
elseif (UNIX)
    if (NOT HEADER MATCHES "^7f454c46")
        message(FATAL_ERROR
                "${TOOL} is not a Linux host binary: the host sub-build picked up the target "
                "toolchain. Configure the host shader tool sub-build with the host compiler.")
    endif ()
endif ()

if (DEFINED EXPECTED)
    execute_process(COMMAND "${TOOL}" --version
            RESULT_VARIABLE result OUTPUT_VARIABLE actual ERROR_VARIABLE detail
            OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 15)
    if (NOT "${result}" STREQUAL "0" OR NOT "${actual}" STREQUAL "${EXPECTED}")
        message(FATAL_ERROR
                "Host tool verification failed for ${TOOL} (exit status ${result}). Expected '${EXPECTED}', "
                "got '${actual}'. ${detail}")
    endif ()
endif ()
