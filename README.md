# QSqlBuilder

Build SQL queries in C++17 with Qt types and an open `QSqlDatabase`. Use strings for a quick lookup and table aliases when a query grows. You can inspect the SQL and bound values before running it.

## Read rows

The examples use an open connection in `db` and a table `users(id, name, role_id, active)`.

```cpp
#include "Query.h"
#include "Selector.h"
#include <QDebug>
#include <QSqlDatabase>
#include <QSqlError>
#include <utility>

QVariantList activeUsers(const QSqlDatabase& db)
{
    Query users(db, "users");
    auto rows = users.select({"id", "name"})
                     .where(OP::EQ("active", true) && OP::GT("id", 10))
                     .orderBy("id", Order::ASC)
                     .limit(20)
                     .perform();

    if (users.hasError())
        qWarning() << users.lastError().text();
    return rows;
}
```

Each row is a `QVariantMap` keyed by column name or alias. An empty list can also mean the query failed. Check `lastError()` on the same `Query` before running another statement.

- `select({"*"})` emits `SELECT *`. Calling `select()` without fields asks Qt for the table's columns.
- Combine predicates with `&&`, `||` and `!`. Use `OP::IS_NULL("role_id")` for SQL NULL. An empty `OP::IN` matches no rows.
- Repeating `where()` or `having()` replaces the previous predicate and its bindings.

## Join tables

```cpp
using namespace QSqlBuilder;

const auto u = TableRef("users").as("u");
const auto r = TableRef("roles").as("r");
const auto t = TableRef("teams").as("t");

Query query(db);
auto rows = query.select(u, {u["id"], r["name"].as("role"), t["name"].as("team")})
    .join(r, u["role_id"] == r["id"])
    .join(t, (r["team_id"] == t["id"]) && (t["active"] == true), Join::LEFT)
    .where(u["active"] == true)
    .perform();
```

Each ON clause can refer to the new table and any earlier one. Use distinct aliases for a self-join. Duplicate result keys are rejected at build time when known, or at execution when the driver reports them.

- `join()` defaults to INNER. Use `crossJoin(t)` for a Cartesian product without ON. Passing `Join::CROSS` with a predicate fails compilation.
- RIGHT JOIN requires database support (SQLite 3.39 or later). Use raw SQL for FULL JOIN where supported.
- Prefer qualified columns in joins. SQLite can read a misspelled bare quoted name like `"naem"` as a string literal. With `r["naem"]` the database reports the missing column.
- String SELECT names use dots for qualification. Each component starts with a letter or underscore and continues with letters, digits or underscores. Use the spelling stored in the database. `TableRef::qualified({"main", "users"})` names two components. `u["a.b"]` names one column containing a literal dot.

## Insert, update and delete

Include `Inserter.h`, `Updater.h` and `Deleter.h` for the corresponding operations.

```cpp
Query users(db, "users", "id");
auto ids = users.insert({"name", "active"})
                .values({"Alice", true})
                .values({"O'Brien", true})
                .perform();
if (users.hasError())
    qWarning() << users.lastError().text();
```

INSERT requires `RETURNING` and converts the first returned column to `int` for each row. Omit the third constructor argument to discover the first primary key column through Qt. Each row must match the field count. SQLite needs version 3.35 or later for this operation.

```cpp
Query users(db, "users");
auto result = users.update({{"active", false}}).where(OP::EQ("id", 42)).execute();
if (!result)
    qWarning() << result.error.text();
else if (result.rowsAffected == 0)
    qInfo() << "No rows affected";
```

DELETE uses the same result type, for example `users.delete_(OP::EQ("id", 42)).execute()`. For both operations, `perform()` returns true only for a positive affected-row count.

UPDATE requires a nonempty value map and either `where(...)` or an explicit `allRows()`. DELETE always requires a predicate.

## Transactions

```cpp
Query users(db, "users");
Query sessions(db, "sessions");
const auto tx = users.withTransaction([&] {
    users.update({{"active", false}}).where(OP::EQ("id", 42)).execute();
    sessions.delete_(OP::EQ("user_id", 42)).execute();
});
if (!tx) {
    qWarning() << tx.error.text();
    if (tx.rollbackError.isValid())
        qWarning() << tx.rollbackError.text();
}
```

All builders using the same connection participate. The first failed operation blocks subsequent library statements on that connection and triggers a rollback attempt. Zero affected rows count as success. The callback continues unless it returns or throws. Exceptions propagate after the rollback attempt.

Check `tx.status` for `Committed`, `RolledBack`, `BeginFailed`, `CommitFailed` or `RollbackFailed`. A nested call on the same connection returns `BeginFailed` without running its callback. The outer transaction continues. The library cannot track errors from a caller-managed `QSqlQuery`.

## Inspect SQL without a connection

```cpp
auto built = Selector("users", {"id"})
    .where(OP::EQ("name", QStringLiteral("r.id")))
    .build();
// SELECT "users"."id" FROM "users" WHERE "name" = ?;
// One QString binding containing r.id
```

`build()` returns either `QSqlBuilder::CompiledQuery` with `sql()` and `bindings()`, or `QSqlBuilder::CompileError` with a message. Standalone builders require explicit fields and an explicit RETURNING expression for INSERT. Execution requires a builder created by a connected `Query`.

Values keep their `QVariant` types. Bindings follow final SQL order, including ON before WHERE, HAVING and pagination, and UPDATE assignments before WHERE. `Query::setQueryLoggingEnabled(true)` logs generated SQL templates.

**Keep SQL syntax under your control.** Pass user data as values. Use `QSqlBuilder::RawSql("COUNT(*)").as("total")` for a trusted projection and `OP::Clause::trustedSql(...)` for a trusted predicate. Write targets, INSERT field lists, explicit RETURNING expressions, ORDER BY, GROUP BY and string HAVING also accept SQL syntax. Keep these fragments free of bind markers. Use `QSqlQuery` directly for custom bindings.

## Connection lifetime

`Query` borrows an open connection. Keep it open and use it in its owning thread. The caller manages closing and removing it. Construction rejects invalid, closed or foreign-thread connections.

Builders retain their execution context even if the original `Query` goes out of scope. Chained calls consume a builder. Move a named builder and keep the result.

```cpp
auto pending = Query(db, "users").select({"id"});
auto rows = std::move(pending).where(OP::EQ("active", true)).perform();
```

For raw SQL, call `performSQL()` on a named `Query`. The returned `QSqlQuery` needs the connection to remain open.

### Existing code

- `Query("users")` opens a private connection per instance using global `Config`. Configure it before starting threads. Destroy the query and its builders in their owning thread. Finish raw results before the last owner goes away. Use `Query(db, "users")` to share a transaction.
- `transact()` returns only whether the transaction committed. Use `withTransaction()` for error details.
- The column-pair form `join("roles", {"role_id", "id"}, Join::INNER)` always joins against the base table. With a connected string-based SELECT it checks metadata for shared projected names. The base table wins unless the first matching join requests the joined table via its fourth argument. The same choice applies to matching WHERE columns.

## Build and test

Requires CMake 3.16+, C++17 and Qt 5.15 or Qt 6 with Core and Sql. Tests also use Qt Test. Link against `QSqlBuilder::QSqlBuilder` when adding this project with `add_subdirectory`.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.7.2/gcc_64
cmake --build build
(cd build && ctest --output-on-failure)
```

The default `unit` and `prepared` tests use disposable SQLite databases. Tests requiring RETURNING skip on older SQLite builds. Set `-DQSQLBUILDER_BUILD_TESTS=OFF` for a library-only build.

For PostgreSQL, enable `-DQSQLBUILDER_BUILD_INTEGRATION_TESTS=ON` at configure time. **Use a fresh, disposable database whose name starts with `qsqlbuilder`.** The suite creates and drops tables.

- Required environment variables are `QSQLBUILDER_TEST_PGHOST`, `QSQLBUILDER_TEST_PGDB` and `QSQLBUILDER_TEST_PGUSER`.
- Optional variables are `QSQLBUILDER_TEST_PGPASSWORD` and `QSQLBUILDER_TEST_PGPORT`. Without the required settings, the integration suite skips.

Database tests cover SQLite and PostgreSQL. See the [roadmap](ROADMAP.md) for planned work and the [architecture notes](docs/architecture.md) for design decisions.

## Credits

Extra thanks to Igor Oferkin for the convenient idea of WHERE clauses.

**GL;HF**
