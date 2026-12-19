# QSqlBuilder library.
#
# Exposes the namespaced CMake target QSqlBuilder::QSqlBuilder.
# Mirrors sqlbuilder.pro: a static library linked against Qt Core and Qt Sql.

add_library(QSqlBuilder STATIC
    Config.cpp
    Query.cpp
    Selector.cpp
    Where.cpp
    Inserter.cpp
    Deleter.cpp
    Updater.cpp
    Config.h
    Query.h
    Selector.h
    Where.h
    Inserter.h
    Deleter.h
    Updater.h)

add_library(QSqlBuilder::QSqlBuilder ALIAS QSqlBuilder)

target_include_directories(QSqlBuilder PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)

target_link_libraries(QSqlBuilder PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Sql)

target_compile_features(QSqlBuilder PUBLIC cxx_std_17)

# Selector.h declares Q_GADGET/Q_ENUM classes; AUTOMOC runs moc on them.
set_target_properties(QSqlBuilder PROPERTIES
    AUTOMOC ON)

# Matches DEFINES in sqlbuilder.pro (private to the library build there as well).
target_compile_definitions(QSqlBuilder PRIVATE QT_USE_QSTRINGBUILDER)
