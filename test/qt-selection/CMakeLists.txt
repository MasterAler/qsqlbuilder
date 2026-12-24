cmake_minimum_required(VERSION 3.16)
project(QSqlBuilderQtSelectionCheck LANGUAGES CXX)

# Regression check for the Qt major selection (#17 review): a parent project
# selects its Qt major first, exactly as an application would, and only then
# adds QSqlBuilder. The library must follow the parent's choice and never drag
# the other major in. Run once per installed major, each in a clean build
# directory; on a machine carrying both SDKs (e.g. WSL Ubuntu 24.04):
#
#   cmake -S test/qt-selection -B build/issue17-qt5-parent -DPARENT_QT_MAJOR=5
#   cmake --build build/issue17-qt5-parent
#   ctest --test-dir build/issue17-qt5-parent --output-on-failure
#   cmake -S test/qt-selection -B build/issue17-qt6-parent -DPARENT_QT_MAJOR=6
#   cmake --build build/issue17-qt6-parent
#   ctest --test-dir build/issue17-qt6-parent --output-on-failure
#
# Valid SDK hints for BOTH majors may be added to prove that preset or stale
# cache hints do not sway the decision (the loaded Qt5::Core / Qt6::Core
# targets do); on WSL Ubuntu 24.04:
#
#   -DQt5Core_DIR=/usr/lib/x86_64-linux-gnu/cmake/Qt5Core \
#    -DQt6Core_DIR=/usr/lib/x86_64-linux-gnu/cmake/Qt6Core

if(NOT PARENT_QT_MAJOR MATCHES "^[56]$")
    message(FATAL_ERROR "Configure with -DPARENT_QT_MAJOR=5 or -DPARENT_QT_MAJOR=6")
endif()

# The parent application picks its Qt before touching QSqlBuilder.
find_package(Qt${PARENT_QT_MAJOR} REQUIRED COMPONENTS Core Sql)

# A generic QT_VERSION_MAJOR must not mask the loaded-target decision.
unset(QT_VERSION_MAJOR)
unset(QT_VERSION_MAJOR CACHE)

add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." qsqlbuilder)

# An embedded library stays test-free and never pulls in Qt Test.
if(TARGET tst_sqlbuilder_unit OR TARGET tst_sqlbuilder_integration)
    message(FATAL_ERROR "QSqlBuilder test targets leaked into the selection check")
endif()
if(DEFINED Qt${PARENT_QT_MAJOR}Test_DIR)
    message(FATAL_ERROR "The embedded QSqlBuilder pulled in Qt Test")
endif()

# The library links exactly the parent's major, never the other one.
get_target_property(_qsqlbuilder_links QSqlBuilder INTERFACE_LINK_LIBRARIES)
foreach(_expected Qt${PARENT_QT_MAJOR}::Core Qt${PARENT_QT_MAJOR}::Sql)
    if(NOT _expected IN_LIST _qsqlbuilder_links)
        message(FATAL_ERROR "QSqlBuilder does not link ${_expected}: ${_qsqlbuilder_links}")
    endif()
endforeach()
if(PARENT_QT_MAJOR STREQUAL "5")
    set(_other_major 6)
else()
    set(_other_major 5)
endif()
foreach(_forbidden Qt${_other_major}::Core Qt${_other_major}::Sql)
    if(_forbidden IN_LIST _qsqlbuilder_links)
        message(FATAL_ERROR
            "QSqlBuilder drags ${_forbidden} into a Qt${PARENT_QT_MAJOR} application: ${_qsqlbuilder_links}")
    endif()
endforeach()

# The application links its chosen Qt and QSqlBuilder; the standalone SQLite
# consumer proves the mix works at run time.
add_executable(qt_selection_consumer "${CMAKE_CURRENT_SOURCE_DIR}/../consumer/main.cpp")
target_link_libraries(qt_selection_consumer PRIVATE
    QSqlBuilder::QSqlBuilder
    Qt${PARENT_QT_MAJOR}::Core
    Qt${PARENT_QT_MAJOR}::Sql)

enable_testing()
add_test(NAME qt-selection COMMAND qt_selection_consumer)