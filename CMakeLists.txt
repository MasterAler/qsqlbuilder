cmake_minimum_required(VERSION 3.16)

project(QSqlBuilder
    VERSION 0.1.0
    DESCRIPTION "Small fluent SQL query builder for Qt/C++"
    LANGUAGES CXX)

option(QSQLBUILDER_BUILD_TESTS
    "Build unit tests (disposable SQLite database, no external database required)" ON)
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

add_subdirectory(sqlbuilder)

if(QSQLBUILDER_BUILD_TESTS OR QSQLBUILDER_BUILD_INTEGRATION_TESTS)
    add_subdirectory(test)
endif()
