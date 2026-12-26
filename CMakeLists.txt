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
# - QSQLBUILDER_QT_MAJOR selects it explicitly for standalone builds (5 or 6).
# - Otherwise a Qt major the parent project already committed to wins: the
#   imported targets it loaded (Qt5::Core / Qt6::Core), or a QT_VERSION_MAJOR
#   it set. Search hints such as Qt*_DIR may come from presets or stale cache
#   entries and never decide on their own; mixing majors is refused, not guessed.
# - With no choice made anywhere, Qt is discovered automatically, Qt 6 first.
set(_qsqlbuilder_loaded_majors "")
foreach(_qsqlbuilder_major IN ITEMS 6 5)
    if(TARGET Qt${_qsqlbuilder_major}::Core)
        list(APPEND _qsqlbuilder_loaded_majors ${_qsqlbuilder_major})
    endif()
endforeach()
list(LENGTH _qsqlbuilder_loaded_majors _qsqlbuilder_loaded_count)

if(QSQLBUILDER_QT_MAJOR)
    if(NOT QSQLBUILDER_QT_MAJOR MATCHES "^[56]$")
        message(FATAL_ERROR "QSQLBUILDER_QT_MAJOR must be 5 or 6, not '${QSQLBUILDER_QT_MAJOR}'")
    endif()
    if(_qsqlbuilder_loaded_count GREATER 0 AND NOT QSQLBUILDER_QT_MAJOR IN_LIST _qsqlbuilder_loaded_majors)
        message(FATAL_ERROR
            "QSQLBUILDER_QT_MAJOR=${QSQLBUILDER_QT_MAJOR} conflicts with the Qt target(s) the parent project already loaded (${_qsqlbuilder_loaded_majors}); "
            "linking both majors is not supported")
    endif()
    set(_qsqlbuilder_conan_qt_args COMPONENTS Core Sql)
    set(_qsqlbuilder_conan_qt_preloaded FALSE)
    set(_qsqlbuilder_qt "Qt${QSQLBUILDER_QT_MAJOR}")
    if(QSQLBUILDER_CONAN_QT_PROVIDER)
        include(cmake/QSqlBuilderConanQt.cmake)
        qsqlbuilder_conan_qt_prepare("${_qsqlbuilder_qt}" "${QSQLBUILDER_CONAN_QT_VERSION}"
            "${QSQLBUILDER_CONAN_QT_CONFIG_DIR}" "${QSQLBUILDER_CONAN_QT_PROVIDER}")
    endif()
    if(NOT _qsqlbuilder_conan_qt_preloaded)
        find_package(${_qsqlbuilder_qt} ${_qsqlbuilder_conan_qt_args} REQUIRED)
        if(QSQLBUILDER_CONAN_QT_PROVIDER)
            qsqlbuilder_conan_qt_check("${_qsqlbuilder_qt}" "${QSQLBUILDER_CONAN_QT_VERSION}"
                "${QSQLBUILDER_CONAN_QT_CONFIG_DIR}" "${QSQLBUILDER_CONAN_QT_PROVIDER}" "${QSQLBUILDER_CONAN_QT_LINKAGE}")
        endif()
    endif()
    set(QT_VERSION_MAJOR ${QSQLBUILDER_QT_MAJOR})
elseif(DEFINED QT_VERSION_MAJOR)
    if(_qsqlbuilder_loaded_count GREATER 0 AND NOT QT_VERSION_MAJOR IN_LIST _qsqlbuilder_loaded_majors)
        message(FATAL_ERROR
            "QT_VERSION_MAJOR=${QT_VERSION_MAJOR} conflicts with the Qt target(s) the parent project already loaded (${_qsqlbuilder_loaded_majors}); "
            "linking both majors is not supported")
    endif()
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql)
elseif(_qsqlbuilder_loaded_count EQUAL 1)
    list(GET _qsqlbuilder_loaded_majors 0 QT_VERSION_MAJOR)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql)
elseif(_qsqlbuilder_loaded_count GREATER 1)
    message(FATAL_ERROR
        "Qt 5 and Qt 6 targets are both loaded by the parent project; "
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
if(QSQLBUILDER_CONAN_QT_PROVIDER STREQUAL "external")
    qsqlbuilder_conan_qt_probe("${_qsqlbuilder_qt}")
endif()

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

if(QSQLBUILDER_CONAN_QT_PROVIDER)
    install(FILES cmake/QSqlBuilderConanQt.cmake DESTINATION ${QSQLBUILDER_CMAKE_PACKAGE_DIR})
endif()
