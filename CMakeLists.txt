cmake_minimum_required(VERSION 3.16)
project(xmpp_persistence VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(XMP_WARNINGS "Enable compiler warnings" ON)
option(XMP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(XMP_BUILD_TESTS "Build the test suite" ON)

if(XMP_WARNINGS)
    if(MSVC)
        add_compile_options(/W4)
    else()
        add_compile_options(-Wall -Wextra -Wpedantic)
    endif()
endif()

if(XMP_WARNINGS_AS_ERRORS)
    if(MSVC)
        add_compile_options(/WX)
    else()
        add_compile_options(-Werror)
    endif()
endif()

add_library(xmpp_persistence STATIC src/xmp_version.c)
target_include_directories(xmpp_persistence PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

if(XMP_BUILD_TESTS)
    enable_testing()

    add_executable(test_scaffold tests/test_scaffold.c)
    target_link_libraries(test_scaffold PRIVATE xmpp_persistence)
    add_test(NAME xmp_scaffold COMMAND test_scaffold)
endif()
