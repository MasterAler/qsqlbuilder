# QSqlBuilder roadmap

Status: development plan, not a feature list or release guarantee. Concrete work, dependencies and acceptance criteria live in [GitHub Issues](https://github.com/MasterAler/qsqlbuilder/issues). The baseline build (#3) has landed. The stages below describe the intended API as the legacy implementation evolves.

## Product direction

A small, composable, parameterized SQL query builder for Qt/C++. The goal is to make typical dynamic SQL fast to write without an ORM, mandatory schema declarations, code generation, or a full SQL parser. Keep familiar chained calls and composable boolean conditions; let callers use regular Qt SQL when the builder is insufficient.

Initial supported targets after verification: Qt 5.15 / Qt 6, C++17, PostgreSQL, SQLite and Microsoft SQL Server via QODBC. MySQL is not a requirement. Keep support claims limited to versions/drivers actually tested.

## Development stages

| Stage | Issues | Exit criteria |
|---|---|---|
| Baseline | #3 | Reproducible CMake/CTest build; isolated tests and CI. |
| Safe query core | #4, #5, #6, #7, #37 | Explicit database ownership; compiled SQL + typed bindings; prepared CRUD; bound values for raw SQL; safe transaction outcomes and explicit full-table writes. |
| Modern DSL | #8, #9, #10, #11, #33, #41 | Structured identifiers, aliases, reusable expressions and arbitrary ON clauses without editing already-generated SQL; native name resolution only; optional declared typed columns, with typed UPDATE, DELETE and INSERT through them. |
| Dialect support | #12, #13 | Verified PostgreSQL, SQLite, SQL Server/QODBC CRUD/transactions and capability matrix; no silent integer-only insert results. SQL Server binary report #1 verified on actual driver. |
| Regression and docs | #15, #16 | Reproducible binding regression tests and working consumer examples; documentation of compatibility decisions. |
| CMake and release | #17 | Build the #16 example with an existing Qt SDK via both a relocatable CMake install and FetchContent. Verify the versioned source archive. |
| Package managers | #22, #23 | Test Conan 2 with external and Conan-managed Qt, then validate a vcpkg overlay with vcpkg-managed Qt. |

Potential follow-ups, deliberately not required to ship a useful first version:
- #14: everyday predicates, grouping, ordering and DISTINCT, split into small PRs (#45, #46, then basic aggregates (#47)). Subqueries are out of the fluent API: `Query::executeSql()` covers them.

Candidate releases: 0.2 (safe core), 0.3 (modern DSL/build), 0.4 (dialect coverage), 1.0 (documented stable API/package). These are proposed planning labels, not committed dates or tags.

## Compilation and execution

Keep the fluent API. A builder stores the statement being written. `build()` compiles that state into SQL and ordered, typed bindings. `execute()` uses the same compilation path and executes the result on the selected connection, and each statement returns its own result (#27). These names describe responsibilities and leave room for API review.

- **#4** lets builders retain a shared `QueryContext` for connection lifetime and execution. Keep that dependency out of expressions, the compiler and compiled statements. Legacy metadata helpers may still use the connection.
- **#5–#6** provide a way to construct and compile ordinary statements with explicit inputs without creating a connected `Query`. There is no metadata lookup left to keep lazy: #27 removed the implicit columns and keys. Supply dialect choices as plain inputs so #12 can vary SQL rendering without duplicating CRUD builders.
- **#6–#8** preserve the distinction between identifiers, bound values and trusted expressions until rendering. #6 establishes the internal representation. #8 adds public references, aliases and quoting. #9 reuses those expressions for JOIN. #10 leaves name resolution to the database (ADR on the issue). #11 adds the optional typed `Column<T>` on top of the same references; #33 and #41 write through them by the same value rules.
- **#5 and #7** separate each operation's result from transaction state. #7 defines how operations participate in a transaction across multiple builders on one connection. A later success must never hide an earlier failure.

## Work order

1. #3 first; narrowly fix the build and make tests safe.
2. Land #4 before integrating #5 into `Query`. Pure compilation work can proceed independently.
3. Migrate CRUD in #6, then prioritize #7 and proceed to #8. Start #15 alongside #7 once #6 lands.
4. #9 and #12 can proceed after #8. Verify #13 after both land. Finish #16 with the verified driver matrix and prepare the CMake package and release in #17.
5. Start with Conan 2 (#22) once the CMake consumer interface is ready. Follow with the vcpkg overlay (#23) using a versioned archive.

## Packaging and distribution

Applications with an existing Qt 5.15 or Qt 6 SDK should be able to use `find_package` or `FetchContent` with the same namespaced target. Neither path requires a package manager. Reuse the standalone SQLite example from #16 to verify each installation method.

The Conan 2 recipe must support an explicitly selected Qt SDK without fetching a second copy. Test Conan-managed Qt separately. The vcpkg overlay uses Qt from vcpkg and works independently of Conan.

After a stable release, consider ConanCenter and the public vcpkg registry separately. Each submission requires maintainer approval. Neither submission nor acceptance gates 1.0.

The existing [binary insert report #1](https://github.com/MasterAler/qsqlbuilder/issues/1) must not be closed merely because parameterized insertion works on SQLite or PostgreSQL.

See [architecture notes](docs/architecture.md) and [agent working rules](AGENTS.md).