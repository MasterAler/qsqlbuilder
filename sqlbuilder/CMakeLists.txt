# QSqlBuilder library.
#
# Exposes the namespaced CMake target QSqlBuilder::QSqlBuilder:
# a static library linked against Qt Core and Qt Sql.

set(public_headers_dir ${PROJECT_SOURCE_DIR}/include/QSqlBuilder)

add_library(QSqlBuilder STATIC
    Query.cpp
    DialectTraits.cpp
    SqlFragment.cpp
    SqlReferences.cpp
    Selector.cpp
    Where.cpp
    Inserter.cpp
    Deleter.cpp
    Updater.cpp
    DialectTraits.h
    QueryContext.h
    SqlFragment.h
    ${public_headers_dir}/Column.h
    ${public_headers_dir}/CompiledQuery.h
    ${public_headers_dir}/Deleter.h
    ${public_headers_dir}/Dialect.h
    ${public_headers_dir}/ExecutionResult.h
    ${public_headers_dir}/InsertResult.h
    ${public_headers_dir}/Inserter.h
    ${public_headers_dir}/QSqlBuilder.h
    ${public_headers_dir}/Query.h
    ${public_headers_dir}/SelectResult.h
    ${public_headers_dir}/Selector.h
    ${public_headers_dir}/SqlReferences.h
    ${public_headers_dir}/TransactionResult.h
    ${public_headers_dir}/TypedInserter.h
    ${public_headers_dir}/Updater.h
    ${public_headers_dir}/Where.h
    ${public_headers_dir}/detail/AssignmentBinding.h
    ${public_headers_dir}/detail/ColumnTraits.h
    ${public_headers_dir}/detail/TypedValues.h)

add_library(QSqlBuilder::QSqlBuilder ALIAS QSqlBuilder)

target_include_directories(QSqlBuilder PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)

target_link_libraries(QSqlBuilder PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Sql)

target_compile_features(QSqlBuilder PUBLIC cxx_std_17)

# Nothing in the library needs moc: no Q_OBJECT, Q_GADGET or Q_ENUM. The test executables
# run AUTOMOC on their own classes.

# Compile-time behavior flag, kept private to the library build.
target_compile_definitions(QSqlBuilder PRIVATE QT_USE_QSTRINGBUILDER)
