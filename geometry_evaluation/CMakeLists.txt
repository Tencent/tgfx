if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.13)
    project(tgfx-geometry_evaluation LANGUAGES CXX)
    set(TGFX_GEOMETRY_EVALUATION_STANDALONE ON)
else ()
    set(TGFX_GEOMETRY_EVALUATION_STANDALONE OFF)
endif ()

option(TGFX_GEOMETRY_EVALUATION_BUILD_TESTS "Build tgfx-geometry_evaluation tests" OFF)

if (TGFX_GEOMETRY_EVALUATION_STANDALONE)
    set(_tgfx_geometry_evaluation_has_dir OFF)
    set(_tgfx_geometry_evaluation_has_lib OFF)
    set(_tgfx_geometry_evaluation_has_inc OFF)
    if (NOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR}" STREQUAL "")
        set(_tgfx_geometry_evaluation_has_dir ON)
    endif ()
    if (NOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY}" STREQUAL "")
        set(_tgfx_geometry_evaluation_has_lib ON)
    endif ()
    if (NOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR}" STREQUAL "")
        set(_tgfx_geometry_evaluation_has_inc ON)
    endif ()

    if (_tgfx_geometry_evaluation_has_dir AND (_tgfx_geometry_evaluation_has_lib OR _tgfx_geometry_evaluation_has_inc))
        message(FATAL_ERROR
                "Specify either TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR or TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY/TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR, not both.")
    endif ()
    if (_tgfx_geometry_evaluation_has_lib AND NOT _tgfx_geometry_evaluation_has_inc)
        message(FATAL_ERROR
                "TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY requires TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR to point at the matching PathKit root directory.")
    endif ()
    if (_tgfx_geometry_evaluation_has_inc AND NOT _tgfx_geometry_evaluation_has_lib)
        message(FATAL_ERROR
                "TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR requires TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY; pass the compiled archive that matches those headers.")
    endif ()

    if (_tgfx_geometry_evaluation_has_dir)
        if (NOT EXISTS "${TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR}/include/core/SkPath.h")
            message(FATAL_ERROR
                    "TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR must point at a PathKit source root containing include/core/SkPath.h: ${TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR}")
        endif ()
        set(TGFX_GEOMETRY_EVALUATION_PATHKIT_ROOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR}")
        add_subdirectory("${TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/pathkit"
                EXCLUDE_FROM_ALL)
        if (NOT TARGET pathkit)
            message(FATAL_ERROR
                    "PathKit source at ${TGFX_GEOMETRY_EVALUATION_PATHKIT_DIR} did not define a 'pathkit' target.")
        endif ()
    elseif (_tgfx_geometry_evaluation_has_lib)
        if (NOT EXISTS "${TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY}")
            message(FATAL_ERROR
                    "TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY does not exist: ${TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY}")
        endif ()
        if (NOT EXISTS "${TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR}/include/core/SkPath.h")
            message(FATAL_ERROR
                    "TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR must be a PathKit root containing include/core/SkPath.h: ${TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR}")
        endif ()
        set(TGFX_GEOMETRY_EVALUATION_PATHKIT_ROOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR}")
    else ()
        message(FATAL_ERROR
                "Standalone tgfx-geometry_evaluation build requires an explicit PathKit dependency. Pass "
                "-DTGFX_GEOMETRY_EVALUATION_PATHKIT_DIR=<pathkit-root> (containing include/core/SkPath.h), or "
                "-DTGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY=<archive> with "
                "-DTGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR=<matching-pathkit-root>.")
    endif ()
else ()
    if (NOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR}" STREQUAL "")
        set(TGFX_GEOMETRY_EVALUATION_PATHKIT_ROOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_INCLUDE_DIR}")
    else ()
        set(TGFX_GEOMETRY_EVALUATION_PATHKIT_ROOT "${CMAKE_SOURCE_DIR}/third_party/pathkit")
    endif ()
endif ()

add_library(tgfx-geometry_evaluation-objects OBJECT
        "${CMAKE_CURRENT_SOURCE_DIR}/src/PathAlgorithms.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/PolystarGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/RepeaterGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/TextPathGeometry.cpp")
target_include_directories(tgfx-geometry_evaluation-objects
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${TGFX_GEOMETRY_EVALUATION_PATHKIT_ROOT}")
# Objects may be linked into shared libraries.
set_target_properties(tgfx-geometry_evaluation-objects PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON)

add_library(tgfx-geometry_evaluation STATIC $<TARGET_OBJECTS:tgfx-geometry_evaluation-objects>)
target_include_directories(tgfx-geometry_evaluation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(tgfx-geometry_evaluation PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON)

if (TGFX_GEOMETRY_EVALUATION_STANDALONE)
    if (_tgfx_geometry_evaluation_has_dir)
        target_link_libraries(tgfx-geometry_evaluation PUBLIC pathkit)
    else ()
        target_link_libraries(tgfx-geometry_evaluation PUBLIC "${TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY}")
    endif ()
endif ()

if (TGFX_GEOMETRY_EVALUATION_BUILD_TESTS)
    enable_testing()
    add_executable(tgfx-geometry_evaluation-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/PathGeometryTest.cpp")
    set_target_properties(tgfx-geometry_evaluation-test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
    target_link_libraries(tgfx-geometry_evaluation-test PRIVATE tgfx-geometry_evaluation)
    if (NOT TGFX_GEOMETRY_EVALUATION_STANDALONE)
        if (TARGET pathkit)
            target_link_libraries(tgfx-geometry_evaluation-test PRIVATE pathkit)
        elseif (NOT "${TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY}" STREQUAL "")
            target_link_libraries(tgfx-geometry_evaluation-test PRIVATE "${TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY}")
        else ()
            message(FATAL_ERROR
                    "tgfx-geometry_evaluation-test in a parent build requires an existing 'pathkit' target or "
                    "TGFX_GEOMETRY_EVALUATION_PATHKIT_LIBRARY; use the standalone tgfx-geometry_evaluation build for isolated tests.")
        endif ()
    endif ()
    add_test(NAME tgfx-geometry_evaluation-test COMMAND tgfx-geometry_evaluation-test)
endif ()
