cmake_minimum_required(VERSION 3.16)
project(xmpp_persistence VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(XMPP_SQLITE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../xmpp-sqlite"
    CACHE PATH "Path to the xmpp-sqlite source tree")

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

if(NOT WIN32)
    find_package(Threads REQUIRED)
endif()

if(NOT TARGET xmpp_sqlite)
    set(XS_BUILD_TESTS OFF)
    add_subdirectory("${XMPP_SQLITE_DIR}" "${CMAKE_BINARY_DIR}/xmpp-sqlite")
endif()

set(XMPP_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../xmpp-platform"
    CACHE PATH "Path to the xmpp-platform source tree")
if(NOT TARGET xmpp_platform)
    set(XP_BUILD_TESTS OFF)
    add_subdirectory("${XMPP_PLATFORM_DIR}" "${CMAKE_BINARY_DIR}/xmpp-platform")
endif()

set(XMPP_REGIONQ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../regionq"
    CACHE PATH "Path to the regionq source tree")
if(NOT TARGET regionq)
    set(RQ_BUILD_TESTS OFF)
    add_subdirectory("${XMPP_REGIONQ_DIR}" "${CMAKE_BINARY_DIR}/regionq")
endif()

set(XMP_MIGRATIONS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/sqlite/migrations")
set(XMP_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(XMP_MIGRATIONS_HEADER
    "${XMP_GENERATED_DIR}/xmp_migrations_generated.h")
file(GLOB XMP_MIGRATION_FILES CONFIGURE_DEPENDS
    "${XMP_MIGRATIONS_DIR}/*.sql")
add_custom_command(
    OUTPUT "${XMP_MIGRATIONS_HEADER}"
    COMMAND "${CMAKE_COMMAND}"
        "-DINPUT_DIR=${XMP_MIGRATIONS_DIR}"
        "-DOUTPUT_FILE=${XMP_MIGRATIONS_HEADER}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_migrations.cmake"
    DEPENDS ${XMP_MIGRATION_FILES}
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_migrations.cmake"
    COMMENT "Generating embedded SQLite migrations"
    VERBATIM)

add_library(xmpp_persistence STATIC
    src/xmp_version.c
    src/xmp_api.c
    src/xmp_async.c
    src/xmp_util.c
    src/xmp_values.c
    src/sqlite/xmp_sqlite.c
    src/sqlite/xmp_sqlite_archive.c
    src/sqlite/xmp_sqlite_room.c
    src/sqlite/xmp_sqlite_admin.c
    src/sqlite/xmp_sqlite_roster.c
    src/sqlite/xmp_sqlite_prefs.c
    ${XMP_MIGRATIONS_HEADER})
target_include_directories(xmpp_persistence PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_include_directories(xmpp_persistence PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${XMP_GENERATED_DIR})
target_link_libraries(xmpp_persistence PRIVATE xmpp_sqlite xmpp_platform regionq)
if(NOT WIN32)
    target_link_libraries(xmpp_persistence PRIVATE Threads::Threads)
endif()

if(XMP_BUILD_TESTS)
    enable_testing()

    add_executable(test_scaffold tests/test_scaffold.c)
    target_link_libraries(test_scaffold PRIVATE xmpp_persistence)
    add_test(NAME xmp_scaffold COMMAND test_scaffold)

    add_executable(test_sqlite_open tests/test_sqlite_open.c
        tests/test_support.c)
    target_link_libraries(test_sqlite_open PRIVATE
        xmpp_persistence xmpp_sqlite xmpp_platform)
    target_include_directories(test_sqlite_open PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_sqlite_open PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp"
        XMP_TEST_MIGRATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/sqlite/migrations")
    if(NOT WIN32)
        target_link_libraries(test_sqlite_open PRIVATE Threads::Threads)
    endif()
    add_test(NAME xmp_sqlite_open COMMAND test_sqlite_open)
    add_test(NAME xmp_migrations_header_ascii
        COMMAND "${CMAKE_COMMAND}" "-DHEADER=${XMP_MIGRATIONS_HEADER}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_migrations_header.cmake")

    add_executable(test_contract_sqlite tests/test_contract_sqlite.c
        tests/contract_archive.c tests/contract_room.c
        tests/contract_admin.c tests/contract_roster.c
        tests/contract_prefs.c tests/test_support.c)
    target_link_libraries(test_contract_sqlite PRIVATE
        xmpp_persistence xmpp_sqlite)
    target_include_directories(test_contract_sqlite PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_contract_sqlite PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp")
    if(NOT WIN32)
        target_link_libraries(test_contract_sqlite PRIVATE Threads::Threads)
    endif()
    add_test(NAME xmp_contract_sqlite COMMAND test_contract_sqlite)

    add_executable(test_alt_contract tests/test_alt_contract.c
        tests/contract_archive.c tests/contract_room.c
        tests/contract_admin.c tests/contract_roster.c
        tests/contract_prefs.c tests/test_support.c)
    target_link_libraries(test_alt_contract PRIVATE
        xmpp_persistence xmpp_sqlite xmpp_platform)
    target_include_directories(test_alt_contract PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_alt_contract PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp")
    if(NOT WIN32)
        target_link_libraries(test_alt_contract PRIVATE Threads::Threads)
    endif()
    add_test(NAME xmp_alt_contract COMMAND test_alt_contract)

    add_executable(xmp_crash_writer tests/helpers/crash_writer.c
        tests/test_support.c)
    target_link_libraries(xmp_crash_writer PRIVATE xmpp_persistence)
    target_include_directories(xmp_crash_writer PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_definitions(xmp_crash_writer PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp")
    if(NOT WIN32)
        target_link_libraries(xmp_crash_writer PRIVATE Threads::Threads)
    endif()

    add_executable(xmp_lock_probe tests/helpers/lock_probe.c
        tests/test_support.c)
    target_link_libraries(xmp_lock_probe PRIVATE xmpp_persistence)
    target_include_directories(xmp_lock_probe PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_definitions(xmp_lock_probe PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp")
    if(NOT WIN32)
        target_link_libraries(xmp_lock_probe PRIVATE Threads::Threads)
    endif()

    add_executable(test_sqlite_helpers tests/test_sqlite_helpers.c
        tests/test_support.c)
    target_link_libraries(test_sqlite_helpers PRIVATE xmpp_persistence)
    target_include_directories(test_sqlite_helpers PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_definitions(test_sqlite_helpers PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp"
        XMP_CRASH_WRITER_PATH="$<TARGET_FILE:xmp_crash_writer>"
        XMP_LOCK_PROBE_PATH="$<TARGET_FILE:xmp_lock_probe>")
    if(NOT WIN32)
        target_link_libraries(test_sqlite_helpers PRIVATE Threads::Threads)
    endif()
    add_dependencies(test_sqlite_helpers xmp_crash_writer xmp_lock_probe)
    add_test(NAME xmp_sqlite_helpers COMMAND test_sqlite_helpers)

    add_executable(test_internal tests/test_internal.c)
    target_link_libraries(test_internal PRIVATE
        xmpp_persistence xmpp_sqlite xmpp_platform)
    target_include_directories(test_internal PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(NOT WIN32)
        target_link_libraries(test_internal PRIVATE Threads::Threads)
    endif()
    add_test(NAME xmp_internal COMMAND test_internal)

    add_executable(test_concurrency tests/test_concurrency.c
        tests/test_support.c)
    target_link_libraries(test_concurrency PRIVATE
        xmpp_persistence xmpp_sqlite xmpp_platform)
    target_include_directories(test_concurrency PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_concurrency PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp")
    if(NOT WIN32)
        target_link_libraries(test_concurrency PRIVATE Threads::Threads)
    endif()
    add_test(NAME xmp_concurrency COMMAND test_concurrency)

    add_executable(test_async tests/test_async.c
        tests/test_support.c)
    target_link_libraries(test_async PRIVATE
        xmpp_persistence xmpp_sqlite xmpp_platform)
    target_include_directories(test_async PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_async PRIVATE
        XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp")
    if(NOT WIN32)
        target_link_libraries(test_async PRIVATE Threads::Threads)
    endif()
    add_test(NAME xmp_async COMMAND test_async)
endif()
