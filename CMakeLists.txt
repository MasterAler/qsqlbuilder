cmake_minimum_required(VERSION 3.16)

project(QSqlBuilder
    VERSION 0.1.0
    DESCRIPTION "Small fluent SQL query builder for Qt/C++"
    LANGUAGES CXX)

# The tests belong to the repository build, not to every consumer: they default to
# ON when this project is the top-level one and OFF when it is embedded through
# add_subdirectory or FetchContent (#17), so an application never inherits the test
# fixtures or the Qt Test dependency. An explicit cache setting always wins.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(QSQLBUILDER_DEFAULT_TESTS ON)
else()
    set(QSQLBUILDER_DEFAULT_TESTS OFF)
endif()

option(QSQLBUILDER_BUILD_TESTS
    "Build unit tests (disposable SQLite database, no external database required)"
    ${QSQLBUILDER_DEFAULT_TESTS})
option(QSQLBUILDER_BUILD_INTEGRATION_TESTS
    "Build opt-in integration tests (require a dedicated PostgreSQL instance configured via environment variables)" OFF)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Sql)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql)

if(QSQLBUILDER_BUILD_TESTS OR QSQLBUILDER_BUILD_INTEGRATION_TESTS)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
    enable_testing()
endif()

# C++17 is the minimum; a caller may raise it with -DCMAKE_CXX_STANDARD.
if(NOT DEFINED CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_subdirectory(sqlbuilder)

if(QSQLBUILDER_BUILD_TESTS OR QSQLBUILDER_BUILD_INTEGRATION_TESTS)
    add_subdirectory(test)
endif()

# The relocatable CMake package (#17): find_package(QSqlBuilder) finds the same
# QSqlBuilder::QSqlBuilder target that add_subdirectory and FetchContent provide.
# The exported files carry no absolute paths, so the install tree can be moved
# and is found through CMAKE_PREFIX_PATH or QSqlBuilder_DIR. Qt Core and Sql are
# resolved for the Qt major this library was built against, with the consumer's
# own Qt selection (its CMAKE_PREFIX_PATH and Qt*_DIR settings); Qt Test never
# becomes a dependency of a consumer.
set(QSQLBUILDER_CMAKE_PACKAGE_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/QSqlBuilder)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/QSqlBuilderConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/cmake/QSqlBuilderConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/QSqlBuilderConfig.cmake
    @ONLY)

install(EXPORT QSqlBuilderTargets
    FILE QSqlBuilderTargets.cmake
    NAMESPACE QSqlBuilder::
    DESTINATION ${QSQLBUILDER_CMAKE_PACKAGE_DIR})

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/QSqlBuilderConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/QSqlBuilderConfigVersion.cmake
    DESTINATION ${QSQLBUILDER_CMAKE_PACKAGE_DIR})
