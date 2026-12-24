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
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

target_link_libraries(QSqlBuilder PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Sql)

target_compile_features(QSqlBuilder PUBLIC cxx_std_17)

# Nothing in the library needs moc: no Q_OBJECT, Q_GADGET or Q_ENUM. The test executables
# run AUTOMOC on their own classes.

# Compile-time behavior flag, kept private to the library build.
target_compile_definitions(QSqlBuilder PRIVATE QT_USE_QSTRINGBUILDER)

# Installed by the relocatable CMake package (#17): the static library, the public
# headers under include/QSqlBuilder and the license. The export set and the config
# files are assembled by the top-level CMakeLists.txt.
install(TARGETS QSqlBuilder
    EXPORT QSqlBuilderTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})

install(DIRECTORY ${PROJECT_SOURCE_DIR}/include/QSqlBuilder
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(FILES ${PROJECT_SOURCE_DIR}/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/qsqlbuilder)
