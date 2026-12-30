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
# Sync shaderc sub-dependencies when the host compiler needs translation or validation.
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
                "${TGFX_SOURCE_DIR}/third_party/shaderc/utils/git-sync-deps"
                WORKING_DIRECTORY "${TGFX_SOURCE_DIR}/third_party/shaderc"
                RESULT_VARIABLE SYNC_RESULT)
        if (NOT SYNC_RESULT EQUAL 0)
            message(FATAL_ERROR "Failed to sync shaderc sub-dependencies. For offline builds, run: python third_party/shaderc/utils/git-sync-deps")
        endif ()
    else ()
        message(FATAL_ERROR "shaderc sub-dependencies missing and Python3 not found. Run manually: python third_party/shaderc/utils/git-sync-deps")
    endif ()
endfunction()
