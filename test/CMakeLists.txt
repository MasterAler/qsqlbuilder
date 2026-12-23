if(QSQLBUILDER_BUILD_TESTS)
    # Unit tests: no external database and no network access required.
    # Pure SQL composition tests plus builder flows against a disposable
    # SQLite database file created in a temporary directory at runtime.
    add_executable(tst_sqlbuilder_unit tst_unit.cpp)

    target_link_libraries(tst_sqlbuilder_unit PRIVATE
        QSqlBuilder::QSqlBuilder
        Qt${QT_VERSION_MAJOR}::Test)

    set_target_properties(tst_sqlbuilder_unit PROPERTIES
        AUTOMOC ON)

    add_test(NAME unit COMMAND tst_sqlbuilder_unit)

    add_executable(tst_sqlbuilder_prepared tst_prepared.cpp)
    target_link_libraries(tst_sqlbuilder_prepared PRIVATE QSqlBuilder::QSqlBuilder Qt${QT_VERSION_MAJOR}::Test)
    target_include_directories(tst_sqlbuilder_prepared PRIVATE ../sqlbuilder)
    set_target_properties(tst_sqlbuilder_prepared PROPERTIES AUTOMOC ON)
    add_test(NAME prepared COMMAND tst_sqlbuilder_prepared)

    # Regression suite (#15): data-driven checks of exact compiled SQL, ordered
    # typed bindings and value round-trips. SQLite rows use a disposable file
    # in a temporary directory; PostgreSQL and SQL Server rows skip unless
    # configured via environment variables (see README.md).
    add_executable(tst_sqlbuilder_regression tst_regression.cpp)
    target_link_libraries(tst_sqlbuilder_regression PRIVATE
        QSqlBuilder::QSqlBuilder
        Qt${QT_VERSION_MAJOR}::Test)
    set_target_properties(tst_sqlbuilder_regression PROPERTIES AUTOMOC ON)
    add_test(NAME regression COMMAND tst_sqlbuilder_regression)

    # A consumer with MIN(a, b) and MAX(a, b) macros active before the first include of the
    # library's headers (the review of issue #47): the headers compile, the two factories of
    # that name are reached through their parenthesized names, and the macros still work.
    add_executable(tst_sqlbuilder_macros tst_macros.cpp)
    target_link_libraries(tst_sqlbuilder_macros PRIVATE
        QSqlBuilder::QSqlBuilder
        Qt${QT_VERSION_MAJOR}::Test)
    set_target_properties(tst_sqlbuilder_macros PROPERTIES AUTOMOC ON)
    add_test(NAME macros COMMAND tst_sqlbuilder_macros)
endif()

if(QSQLBUILDER_BUILD_INTEGRATION_TESTS)
    # Opt-in integration tests: the legacy QtTest suite against a real
    # PostgreSQL database. Never built by default. At runtime the suite is
    # fail-closed: it requires QSQLBUILDER_TEST_PG* environment variables
    # pointing at a dedicated, fresh disposable database (named qsqlbuilder*),
    # verifies both its setup connection and the library's connection reach
    # the same server and database, refuses to reuse pre-existing tables,
    # creates and drops its own tables, and fails on any setup problem.
    # See README.md.
    add_executable(tst_sqlbuilder_integration tst_builder_test.cpp)

    target_link_libraries(tst_sqlbuilder_integration PRIVATE
        QSqlBuilder::QSqlBuilder
        Qt${QT_VERSION_MAJOR}::Test)
    target_include_directories(tst_sqlbuilder_integration PRIVATE ../sqlbuilder)

    set_target_properties(tst_sqlbuilder_integration PROPERTIES
        AUTOMOC ON)

    target_compile_definitions(tst_sqlbuilder_integration PRIVATE QT_FORCE_ASSERTS)

    add_test(NAME integration COMMAND tst_sqlbuilder_integration)
endif()
