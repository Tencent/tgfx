# Script mode (cmake -DTOOL=<path> -P VerifyHostTool.cmake): fails when the host shader tool is not
# a macOS host binary. A cross build's host sub-build runs inside the target's build environment,
# where an inherited SDKROOT can silently turn the "host" tool into a target binary; macOS then
# kills it with SIGKILL the moment the bundle rule runs it, which reads as an unrelated failure.
# Checking the Mach-O platform here turns that into a configure-time style error.
#
# LC_BUILD_VERSION platform values: 1 = macOS, 2 = iOS, 3 = tvOS, 4 = watchOS, 6 = Mac Catalyst.
if (NOT DEFINED TOOL)
    message(FATAL_ERROR "VerifyHostTool.cmake requires -DTOOL=<path to shader_build_tool>")
endif ()

execute_process(COMMAND otool -l "${TOOL}" OUTPUT_VARIABLE OTOOL_OUTPUT RESULT_VARIABLE OTOOL_RESULT)
if (NOT OTOOL_RESULT EQUAL 0)
    message(FATAL_ERROR "otool could not read ${TOOL}; the host shader tool was not built.")
endif ()

if (NOT OTOOL_OUTPUT MATCHES "platform 1([^0-9]|$)")
    message(FATAL_ERROR
            "${TOOL} is not a macOS host binary: the host sub-build picked up the target SDK. "
            "Pin CMAKE_OSX_SYSROOT, CMAKE_OSX_DEPLOYMENT_TARGET and CMAKE_OSX_ARCHITECTURES to the "
            "host's values in the host shader tool sub-build.")
endif ()
