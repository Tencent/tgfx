if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.13)
    project(tgfx-vector LANGUAGES CXX)
endif ()

option(TGFX_VECTOR_BUILD_TESTS "Build tgfx-vector tests" OFF)

add_library(tgfx-vector-objects OBJECT
        "${CMAKE_CURRENT_SOURCE_DIR}/src/RepeaterGeometry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/TrimPathPlan.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/VectorLayout.cpp")
target_include_directories(tgfx-vector-objects
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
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

if (TGFX_VECTOR_BUILD_TESTS)
    enable_testing()
    add_executable(tgfx-vector-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/VectorLayoutTest.cpp")
    set_target_properties(tgfx-vector-test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
    target_link_libraries(tgfx-vector-test PRIVATE tgfx-vector)
    add_test(NAME tgfx-vector-test COMMAND tgfx-vector-test)
endif ()
