# QSqlBuilder roadmap

Status: development plan, not a feature list or release guarantee. Concrete work, dependencies and acceptance criteria live in [GitHub Issues](https://github.com/MasterAler/qsqlbuilder/issues). The code on `master` is the legacy implementation until changes land.

## Product direction

A small, composable, parameterized SQL query builder for Qt/C++. The goal is to make typical dynamic SQL fast to write without an ORM, mandatory schema declarations, code generation, or a full SQL parser. Keep familiar chained calls and composable boolean conditions; let callers use regular Qt SQL when the builder is insufficient.

Initial supported targets after verification: Qt 5.15 / Qt 6, C++17, PostgreSQL, SQLite and Microsoft SQL Server via QODBC. MySQL is not a requirement. Keep support claims limited to versions/drivers actually tested.

## Development stages

| Stage | Issues | Exit criteria |
|---|---|---|
| Baseline | #3 | Reproducible CMake/CTest build; isolated tests and CI; legacy qmake retained initially. |
| Safe query core | #4, #5, #6, #7 | Explicit database ownership; compiled SQL + typed bindings; prepared CRUD; safe transaction outcomes and explicit full-table writes. |
| Modern DSL | #8, #9 | Structured identifiers, aliases, reusable expressions and arbitrary ON clauses without editing already-generated SQL. |
| Dialect support | #12, #13 | Verified PostgreSQL, SQLite, SQL Server/QODBC CRUD/transactions and capability matrix; no silent integer-only insert results. SQL Server binary report #1 verified on actual driver. |
| Regression and docs | #15, #16 | Reproducible binding regression tests and working consumer examples; documentation of compatibility decisions. |
| Packaging | #17 | Versioned release, CMake install/export, tested vcpkg overlay port; propose upstream only with maintainer approval. |

Potential follow-ups, deliberately not required to ship a useful first version:
- #10: optional metadata-aware name resolution (native database behavior remains default).
- #11: optional declared/typed columns, including a no-macro design and a macro experiment only if justified.
- #14: additional commonly used predicates and subqueries, split into small PRs based on real usage.

Candidate releases: 0.2 (safe core), 0.3 (modern DSL/build), 0.4 (dialect coverage), 1.0 (documented stable API/package). These are proposed planning labels, not committed dates or tags.

## How to start

1. #3 first (GLM/Codex); narrowly fix the build and make tests safe.
2. #4 and #5 next (Codex). Coordinate or sequence them because both touch Query; do not make competing changes to the same files.
3. #6, then #7 and #8 (Codex). #15 is a good test-only task for Qwen after #6 lands.
4. #9, #12 and #13 after their dependencies. #10/#11 are design spikes, not implementation mandates. #16 is suitable for Qwen with review once the API is stable.

The existing [binary insert report #1](https://github.com/MasterAler/qsqlbuilder/issues/1) must not be closed merely because parameterized insertion works on SQLite or PostgreSQL.

See [architecture notes](docs/architecture.md) and [agent working rules](AGENTS.md).