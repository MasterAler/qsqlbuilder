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

# Which Qt major this library is built against:
# - QSQLBUILDER_QT_MAJOR picks it explicitly for standalone builds.
# - Otherwise the parent project's own choice is reused: QT_VERSION_MAJOR when
#   it set one, or the single Qt 5/Qt 6 whose packages it already found. An
#   application that selected Qt 5 must never link Qt 6 through this library.
# - With a choice made nowhere, Qt is discovered automatically, Qt 6 first.
set(_qsqlbuilder_found_majors "")
foreach(_qsqlbuilder_major IN ITEMS 6 5)
    set(_qsqlbuilder_major_found FALSE)
    foreach(_qsqlbuilder_marker Qt${_qsqlbuilder_major}_DIR Qt${_qsqlbuilder_major}Core_DIR)
        if(DEFINED ${_qsqlbuilder_marker} AND NOT "${${_qsqlbuilder_marker}}" MATCHES "-NOTFOUND$")
            set(_qsqlbuilder_major_found TRUE)
        endif()
    endforeach()
    if(_qsqlbuilder_major_found)
        list(APPEND _qsqlbuilder_found_majors ${_qsqlbuilder_major})
    endif()
endforeach()
list(LENGTH _qsqlbuilder_found_majors _qsqlbuilder_found_count)

if(QSQLBUILDER_QT_MAJOR)
    if(NOT QSQLBUILDER_QT_MAJOR MATCHES "^[0-9]+$")
        message(FATAL_ERROR "QSQLBUILDER_QT_MAJOR must be a Qt major number such as 5 or 6")
    endif()
    if(NOT _qsqlbuilder_found_majors STREQUAL "" AND NOT QSQLBUILDER_QT_MAJOR IN_LIST _qsqlbuilder_found_majors)
        message(WARNING "QSQLBUILDER_QT_MAJOR=${QSQLBUILDER_QT_MAJOR} differs from the Qt majors already visible to this build: ${_qsqlbuilder_found_majors}")
    endif()
    find_package(Qt${QSQLBUILDER_QT_MAJOR} REQUIRED COMPONENTS Core Sql)
    set(QT_VERSION_MAJOR ${QSQLBUILDER_QT_MAJOR})
elseif(DEFINED QT_VERSION_MAJOR)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql)
elseif(_qsqlbuilder_found_count EQUAL 1)
    list(GET _qsqlbuilder_found_majors 0 QT_VERSION_MAJOR)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql)
elseif(_qsqlbuilder_found_count GREATER 1)
    message(FATAL_ERROR
        "Qt 5 and Qt 6 are both already visible to this build (${_qsqlbuilder_found_majors}); "
        "set QSQLBUILDER_QT_MAJOR=5 or 6 to choose the major for QSqlBuilder")
else()
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Sql)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql)
endif()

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
