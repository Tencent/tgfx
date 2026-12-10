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
endmacro()
