if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.13)
    project(tgfxPath LANGUAGES CXX)
    set(TGFX_PATH_STANDALONE ON)
else ()
    set(TGFX_PATH_STANDALONE OFF)
endif ()

option(TGFX_PATH_BUILD_TESTS "Build tgfxPath tests" OFF)

if (TGFX_PATH_STANDALONE)
    set(_tgfx_path_has_dir OFF)
    set(_tgfx_path_has_lib OFF)
    set(_tgfx_path_has_inc OFF)
    if (NOT "${TGFX_PATH_PATHKIT_DIR}" STREQUAL "")
        set(_tgfx_path_has_dir ON)
    endif ()
    if (NOT "${TGFX_PATH_PATHKIT_LIBRARY}" STREQUAL "")
        set(_tgfx_path_has_lib ON)
    endif ()
    if (NOT "${TGFX_PATH_PATHKIT_INCLUDE_DIR}" STREQUAL "")
        set(_tgfx_path_has_inc ON)
    endif ()

    if (_tgfx_path_has_dir AND (_tgfx_path_has_lib OR _tgfx_path_has_inc))
        message(FATAL_ERROR
                "Specify either TGFX_PATH_PATHKIT_DIR or TGFX_PATH_PATHKIT_LIBRARY/TGFX_PATH_PATHKIT_INCLUDE_DIR, not both.")
    endif ()
    if (_tgfx_path_has_lib AND NOT _tgfx_path_has_inc)
        message(FATAL_ERROR
                "TGFX_PATH_PATHKIT_LIBRARY requires TGFX_PATH_PATHKIT_INCLUDE_DIR to point at the matching PathKit root directory.")
    endif ()
    if (_tgfx_path_has_inc AND NOT _tgfx_path_has_lib)
        message(FATAL_ERROR
                "TGFX_PATH_PATHKIT_INCLUDE_DIR requires TGFX_PATH_PATHKIT_LIBRARY; pass the compiled archive that matches those headers.")
    endif ()

    if (_tgfx_path_has_dir)
        if (NOT EXISTS "${TGFX_PATH_PATHKIT_DIR}/include/core/SkPath.h")
            message(FATAL_ERROR
                    "TGFX_PATH_PATHKIT_DIR must point at a PathKit source root containing include/core/SkPath.h: ${TGFX_PATH_PATHKIT_DIR}")
        endif ()
        set(TGFX_PATH_PATHKIT_ROOT "${TGFX_PATH_PATHKIT_DIR}")
        add_subdirectory("${TGFX_PATH_PATHKIT_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/pathkit"
                EXCLUDE_FROM_ALL)
        if (NOT TARGET pathkit)
            message(FATAL_ERROR
                    "PathKit source at ${TGFX_PATH_PATHKIT_DIR} did not define a 'pathkit' target.")
        endif ()
    elseif (_tgfx_path_has_lib)
        if (NOT EXISTS "${TGFX_PATH_PATHKIT_LIBRARY}")
            message(FATAL_ERROR
                    "TGFX_PATH_PATHKIT_LIBRARY does not exist: ${TGFX_PATH_PATHKIT_LIBRARY}")
        endif ()
        if (NOT EXISTS "${TGFX_PATH_PATHKIT_INCLUDE_DIR}/include/core/SkPath.h")
            message(FATAL_ERROR
                    "TGFX_PATH_PATHKIT_INCLUDE_DIR must be a PathKit root containing include/core/SkPath.h: ${TGFX_PATH_PATHKIT_INCLUDE_DIR}")
        endif ()
        set(TGFX_PATH_PATHKIT_ROOT "${TGFX_PATH_PATHKIT_INCLUDE_DIR}")
    else ()
        message(FATAL_ERROR
                "Standalone tgfxPath build requires an explicit PathKit dependency. Pass "
                "-DTGFX_PATH_PATHKIT_DIR=<pathkit-root> (containing include/core/SkPath.h), or "
                "-DTGFX_PATH_PATHKIT_LIBRARY=<archive> with "
                "-DTGFX_PATH_PATHKIT_INCLUDE_DIR=<matching-pathkit-root>.")
    endif ()
else ()
    if (NOT "${TGFX_PATH_PATHKIT_INCLUDE_DIR}" STREQUAL "")
        set(TGFX_PATH_PATHKIT_ROOT "${TGFX_PATH_PATHKIT_INCLUDE_DIR}")
    else ()
        set(TGFX_PATH_PATHKIT_ROOT "${CMAKE_SOURCE_DIR}/third_party/pathkit")
    endif ()
endif ()

add_library(tgfxPathObjects OBJECT
        "${CMAKE_CURRENT_SOURCE_DIR}/src/PathGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/PolystarGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/RepeaterGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/TextPathGeometry.cpp")
target_include_directories(tgfxPathObjects
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${TGFX_PATH_PATHKIT_ROOT}")
# Objects may be linked into shared libraries.
set_target_properties(tgfxPathObjects PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON)

add_library(tgfxPath STATIC $<TARGET_OBJECTS:tgfxPathObjects>)
target_include_directories(tgfxPath PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(tgfxPath PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON)

if (TGFX_PATH_STANDALONE)
    if (_tgfx_path_has_dir)
        target_link_libraries(tgfxPath PUBLIC pathkit)
    else ()
        target_link_libraries(tgfxPath PUBLIC "${TGFX_PATH_PATHKIT_LIBRARY}")
    endif ()
endif ()

if (TGFX_PATH_BUILD_TESTS)
    enable_testing()
    add_executable(tgfxPathTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/PathGeometryTest.cpp")
    set_target_properties(tgfxPathTests PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
    target_link_libraries(tgfxPathTests PRIVATE tgfxPath)
    if (NOT TGFX_PATH_STANDALONE)
        if (TARGET pathkit)
            target_link_libraries(tgfxPathTests PRIVATE pathkit)
        elseif (NOT "${TGFX_PATH_PATHKIT_LIBRARY}" STREQUAL "")
            target_link_libraries(tgfxPathTests PRIVATE "${TGFX_PATH_PATHKIT_LIBRARY}")
        else ()
            message(FATAL_ERROR
                    "tgfxPathTests in a parent build requires an existing 'pathkit' target or "
                    "TGFX_PATH_PATHKIT_LIBRARY; use the standalone tgfxPath build for isolated tests.")
        endif ()
    endif ()
    add_test(NAME tgfxPathTests COMMAND tgfxPathTests)
endif ()
