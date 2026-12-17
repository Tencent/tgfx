# Auto-sync shaderc sub-dependencies (glslang, SPIRV-Tools, etc.) when a build needs shaderc. Runs at
# configure time and is a no-op once the checkout is complete, so both the root build and the
# standalone shader tool project can call it.
#
# For offline builds set TGFX_OFFLINE and run manually before cmake:
#   python third_party/shaderc/utils/git-sync-deps
#
# Requires TGFX_SOURCE_DIR to point at the tgfx source root.
function(tgfx_sync_shaderc_deps)
    if (EXISTS "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/glslang" AND
        EXISTS "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-tools" AND
        EXISTS "${TGFX_SOURCE_DIR}/third_party/shaderc/third_party/spirv-headers")
        return()
    endif ()
    if (TGFX_OFFLINE)
        message(FATAL_ERROR
                "shaderc sub-dependencies are missing and TGFX_OFFLINE is set. Run manually: "
                "python third_party/shaderc/utils/git-sync-deps")
    endif ()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if (Python3_FOUND)
        message(STATUS "Syncing shaderc sub-dependencies...")
        execute_process(
                COMMAND ${Python3_EXECUTABLE}
                ${TGFX_SOURCE_DIR}/third_party/shaderc/utils/git-sync-deps
                WORKING_DIRECTORY ${TGFX_SOURCE_DIR}/third_party/shaderc
                RESULT_VARIABLE SYNC_RESULT)
        if (NOT SYNC_RESULT EQUAL 0)
            message(FATAL_ERROR "Failed to sync shaderc sub-dependencies. For offline builds, run: python third_party/shaderc/utils/git-sync-deps")
        endif ()
    else ()
        message(FATAL_ERROR "shaderc sub-dependencies missing and Python3 not found. Run manually: python third_party/shaderc/utils/git-sync-deps")
    endif ()
endfunction()
