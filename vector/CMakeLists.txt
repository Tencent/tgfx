if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.13)
    project(tgfx-vector LANGUAGES CXX)
    set(TGFX_VECTOR_STANDALONE ON)
else ()
    set(TGFX_VECTOR_STANDALONE OFF)
endif ()

option(TGFX_VECTOR_BUILD_TESTS "Build tgfx-vector tests" OFF)

if (TGFX_VECTOR_STANDALONE)
    set(_tgfx_vector_has_dir OFF)
    set(_tgfx_vector_has_lib OFF)
    set(_tgfx_vector_has_inc OFF)
    if (NOT "${TGFX_VECTOR_PATHKIT_DIR}" STREQUAL "")
        set(_tgfx_vector_has_dir ON)
    endif ()
    if (NOT "${TGFX_VECTOR_PATHKIT_LIBRARY}" STREQUAL "")
        set(_tgfx_vector_has_lib ON)
    endif ()
    if (NOT "${TGFX_VECTOR_PATHKIT_INCLUDE_DIR}" STREQUAL "")
        set(_tgfx_vector_has_inc ON)
    endif ()

    if (_tgfx_vector_has_dir AND (_tgfx_vector_has_lib OR _tgfx_vector_has_inc))
        message(FATAL_ERROR
                "Specify either TGFX_VECTOR_PATHKIT_DIR or TGFX_VECTOR_PATHKIT_LIBRARY/TGFX_VECTOR_PATHKIT_INCLUDE_DIR, not both.")
    endif ()
    if (_tgfx_vector_has_lib AND NOT _tgfx_vector_has_inc)
        message(FATAL_ERROR
                "TGFX_VECTOR_PATHKIT_LIBRARY requires TGFX_VECTOR_PATHKIT_INCLUDE_DIR to point at the matching PathKit root directory.")
    endif ()
    if (_tgfx_vector_has_inc AND NOT _tgfx_vector_has_lib)
        message(FATAL_ERROR
                "TGFX_VECTOR_PATHKIT_INCLUDE_DIR requires TGFX_VECTOR_PATHKIT_LIBRARY; pass the compiled archive that matches those headers.")
    endif ()

    if (_tgfx_vector_has_dir)
        if (NOT EXISTS "${TGFX_VECTOR_PATHKIT_DIR}/include/core/SkPath.h")
            message(FATAL_ERROR
                    "TGFX_VECTOR_PATHKIT_DIR must point at a PathKit source root containing include/core/SkPath.h: ${TGFX_VECTOR_PATHKIT_DIR}")
        endif ()
        set(TGFX_VECTOR_PATHKIT_ROOT "${TGFX_VECTOR_PATHKIT_DIR}")
        add_subdirectory("${TGFX_VECTOR_PATHKIT_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/pathkit"
                EXCLUDE_FROM_ALL)
        if (NOT TARGET pathkit)
            message(FATAL_ERROR
                    "PathKit source at ${TGFX_VECTOR_PATHKIT_DIR} did not define a 'pathkit' target.")
        endif ()
    elseif (_tgfx_vector_has_lib)
        if (NOT EXISTS "${TGFX_VECTOR_PATHKIT_LIBRARY}")
            message(FATAL_ERROR
                    "TGFX_VECTOR_PATHKIT_LIBRARY does not exist: ${TGFX_VECTOR_PATHKIT_LIBRARY}")
        endif ()
        if (NOT EXISTS "${TGFX_VECTOR_PATHKIT_INCLUDE_DIR}/include/core/SkPath.h")
            message(FATAL_ERROR
                    "TGFX_VECTOR_PATHKIT_INCLUDE_DIR must be a PathKit root containing include/core/SkPath.h: ${TGFX_VECTOR_PATHKIT_INCLUDE_DIR}")
        endif ()
        set(TGFX_VECTOR_PATHKIT_ROOT "${TGFX_VECTOR_PATHKIT_INCLUDE_DIR}")
    else ()
        message(FATAL_ERROR
                "Standalone tgfx-vector build requires an explicit PathKit dependency. Pass "
                "-DTGFX_VECTOR_PATHKIT_DIR=<pathkit-root> (containing include/core/SkPath.h), or "
                "-DTGFX_VECTOR_PATHKIT_LIBRARY=<archive> with "
                "-DTGFX_VECTOR_PATHKIT_INCLUDE_DIR=<matching-pathkit-root>.")
    endif ()
else ()
    if (NOT "${TGFX_VECTOR_PATHKIT_INCLUDE_DIR}" STREQUAL "")
        set(TGFX_VECTOR_PATHKIT_ROOT "${TGFX_VECTOR_PATHKIT_INCLUDE_DIR}")
    else ()
        set(TGFX_VECTOR_PATHKIT_ROOT "${CMAKE_SOURCE_DIR}/third_party/pathkit")
    endif ()
endif ()

add_library(tgfx-vector-objects OBJECT
        "${CMAKE_CURRENT_SOURCE_DIR}/src/PathAlgorithms.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/PolystarGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/RepeaterGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/TextPathGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/VectorContext.cpp")
target_include_directories(tgfx-vector-objects
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${TGFX_VECTOR_PATHKIT_ROOT}")
# Objects may be linked into shared libraries.
set_target_properties(tgfx-vector-objects PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON)

add_library(tgfx-vector STATIC $<TARGET_OBJECTS:tgfx-vector-objects>)
target_include_directories(tgfx-vector PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(tgfx-vector PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON)

if (TGFX_VECTOR_STANDALONE)
    if (_tgfx_vector_has_dir)
        target_link_libraries(tgfx-vector PUBLIC pathkit)
    else ()
        target_link_libraries(tgfx-vector PUBLIC "${TGFX_VECTOR_PATHKIT_LIBRARY}")
    endif ()
endif ()

if (TGFX_VECTOR_BUILD_TESTS)
    enable_testing()
    add_executable(tgfx-vector-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/PathGeometryTest.cpp")
    set_target_properties(tgfx-vector-test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
    target_link_libraries(tgfx-vector-test PRIVATE tgfx-vector)
    if (NOT TGFX_VECTOR_STANDALONE)
        if (TARGET pathkit)
            target_link_libraries(tgfx-vector-test PRIVATE pathkit)
        elseif (NOT "${TGFX_VECTOR_PATHKIT_LIBRARY}" STREQUAL "")
            target_link_libraries(tgfx-vector-test PRIVATE "${TGFX_VECTOR_PATHKIT_LIBRARY}")
        else ()
            message(FATAL_ERROR
                    "tgfx-vector-test in a parent build requires an existing 'pathkit' target or "
                    "TGFX_VECTOR_PATHKIT_LIBRARY; use the standalone tgfx-vector build for isolated tests.")
        endif ()
    endif ()
    add_test(NAME tgfx-vector-test COMMAND tgfx-vector-test)
endif ()
