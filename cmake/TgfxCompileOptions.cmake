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
# The warning set every tgfx target compiles with. Kept in one module so the root build and the
# standalone shader tool project cannot drift apart: both compile the tool's sources, and the tool
# must fail on the same warnings the library does.
#
# Requires TGFX_COMPILE_OPTIONS to exist in the calling scope; the macro appends to it.
macro(tgfx_append_warning_options)
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        list(APPEND TGFX_COMPILE_OPTIONS -Werror -Wall -Wextra -Weffc++ -Wconversion -pedantic
                -Werror=return-type -Wno-unused-command-line-argument)
    endif ()

    if (MSVC)
        list(APPEND TGFX_COMPILE_OPTIONS "/utf-8")
        list(APPEND TGFX_COMPILE_OPTIONS /w44251 /w44275)
        list(APPEND TGFX_COMPILE_OPTIONS /W4)
    endif (MSVC)

    if (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        # The uniform-table macros pass a function-like macro name through a variadic callback and
        # rely on the standard rescan to invoke it. cl's traditional preprocessor leaves that name
        # in the translation unit as an identifier; clang-cl already follows the standard behaviour.
        list(APPEND TGFX_COMPILE_OPTIONS "/Zc:preprocessor")
    endif ()
endmacro()
