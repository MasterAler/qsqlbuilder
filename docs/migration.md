# Migrating to the public API from issue #27

Public types now live in `QSqlBuilder`, including `QSqlBuilder::Query`, the
CRUD builders, `Join`, `Order` and `QSqlBuilder::OP::Clause`. Link the CMake
target `QSqlBuilder::QSqlBuilder` and include `<QSqlBuilder/QSqlBuilder.h>` or
an individual header such as `<QSqlBuilder/Query.h>` or `<QSqlBuilder/Where.h>`.

## Connection and results

Before, `Query` could store the target table, and `perform()` returned the data
directly:

```cpp
#include "Query.h"
#include "Selector.h"

Query q(db, "users");
auto rows = q.select({"id", "name"}).where(OP::EQ("active", true)).perform();
```

Now the application opens and owns `db`. Each statement names its table and
`execute()` returns a result with its own status and data:

```cpp
#include <QSqlBuilder/QSqlBuilder.h>
#include <QDebug>

using namespace QSqlBuilder;

Query q(db);
const auto result = q.select("users", {"id", "name"})
    .where(OP::EQ("active", true))
    .orderBy("id", Order::ASC)
    .limit(1).execute();
if (result) {
    for (const auto& row : result.rows)
        qDebug() << row.value("name");
} else {
    qWarning() << result.error.text();
}
```

`SelectResult::rows` is a collection even with `limit(1)`. A successful empty
collection means the query returned no rows. `limit(0)` now returns an empty
page, including with an offset. Negative limits now fail compilation. Omit
`limit()` to return all matching rows. SQL Server requires `orderBy()` even
for a zero-sized page. Use `selectAll("users")` for all base-table
columns. For INSERT, name the returned columns explicitly and read
`InsertResult::rows`, subject to the dialect's support for returned columns:

```cpp
const auto created = q.insert("users", {"name"}).values({"Ada"}).returning({"id"}).execute();
```

For writes, replace a map passed to `update()` with chained `set()` calls.
Replace `delete_(predicate)` with `deleteFrom(table).where(predicate)`.
`ExecutionResult::rowsAffected` gives the driver's count. Zero is a successful
write with no matching rows. Use `allRows()` to request an unfiltered write.

## Transactions and SQL expressions

| Before | Now |
| --- | --- |
| `bool ok = q.transact([&] { /* writes */ });` | `bool ok = q.transact(callback).committed();` |
| `q.withTransaction(std::move(callback))` | `const auto result = q.transact(callback);` |
| `q.performSQL("SELECT name FROM users WHERE id = ?", {42})` | `q.executeSql("SELECT name FROM users WHERE id = ?", {42})` |
| `orderBy("LOWER(name)", Order::ASC)` | `orderBy(RawSql("LOWER(name)"), Order::ASC)` |
| `groupBy("DATE(created_at)")` | `groupBy(RawSql("DATE(created_at)"))` |
| `having("COUNT(*) > 1")` | `having(OP::Clause::trustedSql("COUNT(*) > 1"))` |
| `Query::setQueryLoggingEnabled(true)` | `QLoggingCategory::setFilterRules("qsqlbuilder.sql.debug=true")` |

For transaction details, inspect `TransactionResult::status`, `error` and
`rollbackError`. Table and column strings are identifiers. Use
`TableRef::qualified({"schema", "table"})` for a schema-qualified table.
`RawSql` and `trustedSql()` take trusted, parameter-free expressions.
Bind values in a complete SQL statement with `executeSql(sql, bindings)`.

## Standalone CMake consumer

The [consumer](../test/consumer) configures separately with `add_subdirectory`
and links only to `QSqlBuilder::QSqlBuilder`. Set `CMAKE_PREFIX_PATH` to an
installed Qt SDK if CMake needs help finding it:

```sh
cmake -S test/consumer -B build/consumer -DCMAKE_BUILD_TYPE=Release
cmake --build build/consumer --config Release
(cd build/consumer && ctest -C Release --output-on-failure)
```
