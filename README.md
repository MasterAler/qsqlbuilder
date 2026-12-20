# QSqlBuilder

A small C++ library, built over Qt, that provides rapid building & executing of SQL queries, hiding raw query text. 

### What is it? What for?

Well, here is a simple & easy-to-use (I hope!) SQL query builder using Qt's types and database interaction classes.
It uses all the same QSqlDatabase, QSqlQuery, etc., but you'll be saved the effort of writing 100500 strings with SQL (*and checking errors in each of them*) in your sources.
Most of the documentation is provided as Doxxygen comments, unit-test subproject also demonstates the usage.

For some sophisticated purposed you'd probably like to use some ORM, for example an excellent [sqlpp11](https://github.com/rbock/sqlpp11), but sometimes you *just don't need that much*. That could be a fine time-saver in the case.

When a thing like the descibed here could be of use:

* You are writing a small Qt backend (whatever reason there be, ex.: small application service with API, that was my case)
* Your Qt client is small and doesn't need a real ORM (ex.: SQLITE used)
* You need code mocking or *fast implementing* of smth.
* You are going to change your database structure a lot later and that's where a good C++ ORM will bring you pain 

In other languages there exist reflection, LINQ (in C#) and other conveniences. But in C++ a small custom builder can help instead.
Basic CRUD (create + read + update + delete) are implemented, by "create" an INSERT query is meant.

## Usage

There is a `Query` class, which is supposed to be used locally/on demand/once per set of requests. Should not be a global state. Other classes are internal generators and are designed to be rvalue-only. Thread-safety is that of `QSqlDatabase`: a `Query` belongs to the thread it was created in, and so does its connection. Of course, the generators consist of string manipulations only, that's pretty safe, but if you start a transaction in one thread (thransactions are supported) and perform a SELECT in the ither -- that should cause a failure. Exactly as it does with the QSqlDatabase. You can still have a `Query` lvalue instance (it is move-constructible). By the way, despite the methods returning some internall classes all the time, it won't cost you much in terms of performance, the classes are not only lightweight but also heavily use copy elision everywhere.

 The rest is better shown by example.

### Connections and lifetime

Hand `Query` a connection you own: it is borrowed and never opened, closed or removed by the library.

```cpp
{
    QSqlDatabase db = QSqlDatabase::addDatabase("QPSQL", "my_connection");
    db.setHostName("127.0.0.1");
    db.setDatabaseName("db_name");
    db.setUserName("root");
    db.open();

    Query query(db, "my_table");                  // db is borrowed, not taken over
    auto rows = query.select({"id", "name"}).perform();

    Query another(db, "other_table");             // any number of Query objects on one connection,
    QSqlQuery raw = query.performSQL("SELECT 1"); // they share it and its transactions
}                                                // all Query objects are gone here
QSqlDatabase::removeDatabase("my_connection");   // the owner disposes of the connection itself
```

- The connection must be valid, open and belong to the calling thread when `Query` is constructed, otherwise `std::invalid_argument` or `std::runtime_error` is thrown.
- If the owner closes or removes the connection later, every operation fails predictably: a `QSqlQuery` detached from every connection, an empty result or `false`, plus a `QSqlError::ConnectionError` in `lastError()`. Nothing is ever executed on another connection: left to itself, `QSqlQuery` falls back to the application's default connection when given an invalid handle, and a statement attempted later through such a returned object is refused as well. There is no automatic reconnect: reopen the connection and the same `Query` keeps working.
- Builders keep a shared reference to the `Query`'s execution context, not to the `Query` object, so a builder stored from a temporary `Query` stays valid:

```cpp
auto pending = Query(db, "my_table").select({"id"}).where(OP::GT("id", 10));
auto rows = std::move(pending).perform();   // fine, the temporary Query is long gone
```

Errors are recorded in that context and read through `lastError()` of a living `Query`, so keep the `Query` in a variable when you need the details.
- `Query` is move-only. A moved-from `Query` may only be destroyed or assigned to; any other call throws `std::logic_error`.
- Threads: a `Query` belongs to the thread it was created in; used from another thread, every operation fails with a connection error. A `Query` created from `Config` must also be destroyed in that thread, and so must the builders created from it: its connection is closed and removed by the thread that releases the last reference. A `Query` over a borrowed connection can be destroyed anywhere.

### Legacy: `Config`

For source compatibility a `Query` can still be created from the global `Config` parameters. Every such `Query` opens its own private connection and owns it: the connection is closed and removed once the `Query` and everything created from it are destroyed. There is no shared connection anymore.

```cpp
Config::setConnectionParams("QPSQL", "127.0.0.1", "db_name", "root", ""); // specify your connection parameters here
Config::setConnectionPort(5433); // optional non-default TCP port, applied to every Query created afterwards
Query::setQueryLoggingEnabled(true); // enable/disable logging via qDebug()
```

This deliberately differs from the behavior before issue #4, when all `Query` objects shared one process-wide connection that every `Query` destructor closed:

- a `transact()` covers only the `Query` it is called on; two `Query` objects no longer share a connection or a transaction;
- each `Query` costs one connection open, so prefer the borrowed form above;
- `QSqlQuery` objects returned by `performSQL()` must be consumed before the owning `Query` is destroyed (Qt's own rule for `removeDatabase()`): the result is bound to the connection and keeps neither the `Query` nor its connection alive, which is why `performSQL()` is refused on a temporary `Query` at compile time. A borrowed connection has no such restriction;
- `Config` is global unsynchronized state: configure it once, before creating queries from several threads.

Logging is essentially useful to check the generated SQL for better understanding the concept, it's likely that examples do not cover all the caveats. The examples below use the short `Query("my_table")` form for brevity.

### Compiling and binding

`build()` returns a `QSqlBuilder::CompilationResult`, containing either a
`CompiledQuery` with `sql()` and ordered `bindings()`, or a `CompileError`
with a message. The same compiler supplies the statement that `perform()`
prepares and executes. Execution keeps the legacy return types and reports
compilation and driver errors through `Query::lastError()`; UPDATE and DELETE
additionally return the affected-row count or the error from `execute()`.
With logging enabled, generated CRUD logs the SQL template with placeholders.

Construct a builder directly to inspect its SQL before registering a database:

```cpp
#include "Selector.h"

auto built = Selector("my_table", {"id", "name"})
    .where(OP::EQ("name", QStringLiteral("r.id")))
    .build();
// SELECT "my_table"."id", "my_table"."name" FROM "my_table" WHERE "name" = ?;
// bindings: one QString containing r.id
```

The other standalone forms are `Inserter(table, fields, returning).values(row)`,
`Updater(table, values)` and `Deleter(table, clause)`. Use a builder from a
connected `Query` to call `perform()`. Calling it on a standalone builder
throws `std::logic_error`.

- Predicate arguments, INSERT rows, UPDATE values and pagination counts are
  bound as typed `QVariant`s. Whitespace, Unicode and bytes are passed to Qt
  unchanged. UPDATE binds SET values in `QVariantMap` key order before WHERE.
  INSERT binds left to right within each row, in the order of `values()` calls.
- Comparisons and nonempty IN follow SQL's NULL semantics. Use `OP::IS_NULL`
  or `!OP::IS_NULL` to match NULL or non-NULL rows. Empty IN compiles to
  `1 = 0`. Repeated `where()` calls replace the predicate and its bindings.
- Legacy INSERT, UPDATE and DELETE target strings, INSERT field lists,
  ORDER BY, GROUP BY, string HAVING and explicit RETURNING strings accept trusted
  SQL. UPDATE keys are quoted as single identifiers. Use
  `OP::Clause::trustedSql()` for a trusted predicate. Supply parameter-free
  SQL to these entry points and to `RawSql`. Use a caller-managed `QSqlQuery`
  for custom placeholders or syntax the driver interprets as bind markers.
- `OP::Clause::getSQl()` and `escapeValue()` were removed. Use
  `Clause::build()` to inspect a predicate and its bindings. The old
  `Clause(field, op, value)` constructor is deprecated. Its operator and
  right-hand operand are trusted SQL.
- Connected builders read metadata at build time for an omitted SELECT
  projection and an omitted INSERT key. The explicit metadata getters also
  query the connection on demand. Standalone builders take the projection and
  RETURNING expression explicitly. JOINs never trigger a lookup: the database
  resolves the references.

### Structured SELECT references

```cpp
using namespace QSqlBuilder;

const auto u = TableRef::qualified({"main", "users"}).as("u");
const auto r = TableRef("roles").as("r");
const auto sameRole = u["role_id"] == r["id"];        // two identifiers
const auto hasName = u["name"] == QStringLiteral("r.id");  // one bound value

auto built = Selector(u, {u["id"].as("user_id"), u["name"]}).where(hasName).build();
auto rows = Query(db).select(u, {u["id"].as("user_id"), u["name"]}).where(hasName).perform();
```

`TableRef(name)`, `ColumnRef(name)`, `table[name]` and `.as(alias)` take
one literal identifier component each, including spaces, dots or double quotes.
Use `qualified({...})` to supply multiple components. The renderer puts double
quotes around each component, doubles embedded quotes and rejects missing,
blank or NUL-containing components at build time. An aliased table qualifies
its columns with the alias. A single-source SELECT also qualifies bare
projection columns with the table or its alias, and `select()` without fields
qualifies every column it discovers with the table, joined or not. References
and predicates own their inputs and can be reused after the original table
objects are destroyed.

Legacy SELECT table, JOIN table and projection strings accept simple names
separated by dots. Each component starts with a letter or underscore, followed
by letters, numbers or underscores. `select({"*"})` still expands via SQL.
These names are now quoted and preserve case, so use the stored spelling on
databases that fold unquoted names. Legacy `OP` column strings also split on
dots and quote each component, including embedded quotes. The `OP` helpers
also accept structured columns, for example `OP::IS_NULL(ColumnRef("a.b"))`
for a column whose name contains a literal dot.

Migrate projection expressions such as `select({"COUNT(*) AS total"})` to
`select(TableRef("users"), {RawSql("COUNT(*)").as("total")})`. For an alias on
a column, use `u["name"].as("display_name")`. The driver supplies the keys in
each result `QVariantMap` and may normalize quoted names. Duplicate keys fail
at build time when the names are known and at execution when the driver
reports duplicates, for example with `*` or a raw expression. Give the
projected columns distinct aliases to keep both values.

### Raw SQL (something too complex to be generated)

```cpp
const auto query = Query(db, "my_table");
QSqlQuery q = query.performSQL("SELECT _id, name FROM my_table LIMIT 3;"); // keep query alive while q is used
```
Should be something *really* complex, then use a plin QSqlQuery, as usually, the connection would be already configured.

### Select

```cpp
auto res = Query("my_table")
                .select({"id", "name"})
                .where(OP::EQ("some_field", "some_value") && OP::LE("id", 1234))
                .orderBy("id", Order::DESC)
                .limit(3)
                .offset(20)
                .perform();

auto res = Query("my_table")
                .select({"id", "name", "guid"})
                .where(OP::IN("id", {23, 55, 66, 77}) || !OP::IS_NULL("some_key"))
                .orderBy("id", Order::ASC)
                .perform();
``` 
The result is a `QVariantList` of `QVariantMap` rows keyed by column name or projection alias.

NOTE: the WHERE part is implemented cpp-style, it generates lots of braces, but that is how your natural cpp logic is being translated into SQL without surprising permutations. Order of the calls does not matter, except for joins. That WHERE clauses are used by all the generators internally.

### Delete

```cpp
const auto query = Query("my_table"); // yeah, you can have a variable
bool ok = query.delete_(OP::IN("id", {11, 22, 33})).perform();
```
Pretty simple, result means "affected rows > 0". The clause is mandatory:
deleting every row takes an explicit one, for example
`query.delete_(OP::Clause::trustedSql("1 = 1"))`.

`execute()` returns the outcome instead of the `bool`: the affected-row
count, zero included, or the error.

```cpp
const auto result = query.delete_(OP::EQ("id", 11)).execute();
if (!result)
    qWarning() << result.error.text();   // not executed: compile, connection, prepare or execution
                                          // failure, or the transaction had already failed
else if (result.rowsAffected == 0)
    qInfo() << "no such row";            // executed fine, nothing matched
```
 
### Update

```cpp
bool ok = query
            .update({{"descr", "OLOLOLO"}})
            .where(OP::LE("id", 100500))
            .perform();
```
Same as DELETE, result means "affected rows > 0", and `execute()` reports
zero rows apart from errors. An empty UPDATE value map fails compilation.
An UPDATE without `where()` rewrites the whole table, so it fails compilation
too until `allRows()` allows exactly that:

```cpp
bool ok = query.update({{"descr", "OLOLOLO"}}).allRows().perform();
```

Migration: an `update()` call without `where()` that used to rewrite every
row now fails with a statement error; add `allRows()` where the whole table
is the target and `where()` everywhere else.

### Insert

```cpp
auto ids = query
            .insert({"some_number", "guid", "date"})
            .values({42, QUuid::createUuid().toString(), QDate::currentDate()})
            .values({42, QUuid::createUuid().toString(), QDate::currentDate().addDays(3)})
            .values({42, QUuid::createUuid().toString(), QDate::currentDate().addDays(-3)})
            .perform();
```
Returns the first column of each returned row as an `int`, preserving the
legacy result API. INSERT requires `RETURNING` support in the driver and
database. For a connected `Query` the default is the first column of the
primary key reported by Qt. Pass a trusted expression as the key, for example
`Query("my_table", "some_col")`, to override it. A missing key, missing
fields or rows, or any mismatch between the field count and a row's size fails
compilation before execution. Generated keys and dialect support are tracked
in [#12](https://github.com/MasterAler/qsqlbuilder/issues/12). The SQL Server
binary insert report remains open pending verification on QODBC in
[#13](https://github.com/MasterAler/qsqlbuilder/issues/13).

### Transactions

Here is a sample from the project's self-test:

```cpp
auto query = Query(TARGET_TABLE);

const QString GOOD_NAME {"GOOD_TRANSACTION"};
const QString BAD_NAME {"BAD_TRANSACTION"};

bool ok = query.transact([&]{ // don't use default capture in real project
    auto ids = query
            .insert({"_otype", "guid", "name"})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .perform();

    Q_ASSERT(ids.count() == 2);
    Q_ASSERT(!query.hasError()); // yaeh, error checking works

    bool d_ok = query.delete_(OP::EQ("_id", ids.first())).perform();
    Q_ASSERT(d_ok);
    Q_ASSERT(!query.hasError());
});
Q_ASSERT(ok);

// The transaction has been commited, we can check that there's only one record on the table
auto check1 = query.select().where(OP::EQ("name", GOOD_NAME)).perform();
Q_ASSERT(!query.hasError());
Q_ASSERT(check1.count() == 1);
 ```

 ... and here goes a "bad" transaction, that's been rollbacked:

```cpp
ok = query.transact([&]{
    auto ids = query
            .insert({"_otype", "guid", "name"})
            .values({33, QUuid::createUuid().toString(), BAD_NAME})
            .values({33, QUuid::createUuid().toString(), BAD_NAME})
            .perform();
    Q_ASSERT(ids.count() == 2);
    Q_ASSERT(!query.hasError());

    bool d_ok = query.delete_(OP::EQ("_id_OOPS", ids.first())).perform();
    Q_ASSERT(!d_ok);
    Q_ASSERT(query.hasError());
});
Q_ASSERT(!ok);

// Nothing's been inserted due to the error, after rollback we can check it
auto check2 = query.select().where(OP::EQ("name", BAD_NAME)).perform();
Q_ASSERT(!query.hasError());
Q_ASSERT(check2.isEmpty()); 
```

`transact()` reports plain success/failure; it is the compatibility form of
`withTransaction()`, which says how the transaction ended:

```cpp
const auto result = query.withTransaction([&]{ /* the same body as above */ });

if (!result)
    qWarning() << result.error.text();          // the first operation that failed
// result.status: Committed, RolledBack, BeginFailed, CommitFailed or RollbackFailed
```

- Every operation that fails on the connection during the call decides the outcome: the first failure is `error`, rolls the transaction back and is recorded as `lastError()` as well. Compilation, connection, prepare and execution failures all count, also before any SQL reaches the driver, and so does a driver call that fails without reporting an error.
- After a failure nothing more is sent to the driver on that connection, raw SQL included: an engine may end the transaction by itself (SQLite does for some errors), and a statement sent afterwards would run and persist outside it. Each further operation fails with a transaction error naming the cause; `execute()` reports `ExecutionResult::Status::TransactionFailed` for it.
- Every `Query` on the connection takes part, and so does a builder retained from a temporary `Query`: they share the database transaction although their `lastError()`s are separate. Operations on other connections, a `QSqlQuery` driven by the caller and a transaction begun outside the library with `QSqlDatabase::transaction()` are not seen.
- `BeginFailed`: nothing ran, because the connection cannot be used, `BEGIN` failed or the call is nested. Nested transactions are refused on every database: the inner body never runs and the outer transaction goes on, whereas PostgreSQL alone would let the inner commit commit the outer transaction as well. A transaction on another connection inside the body is separate.
- `CommitFailed`: `error` is the `COMMIT` failure, a `ROLLBACK` is attempted and `rollbackError` is set when that failed too. `RollbackFailed`: `error` is the failed operation, `rollbackError` the failed `ROLLBACK`; the connection may still be in a transaction, or the engine had ended it already (SQLite then answers the `ROLLBACK` with "no transaction is active"), in which case the data is still as rolled back because nothing ran after the failure.
- An exception thrown by the body is rethrown after the rollback. A `ROLLBACK` that fails on the way is recorded as `lastError()` and warned about.
- An error recorded before the transaction does not affect it.

### Select with JOINs

```cpp
using namespace QSqlBuilder;

const auto u = TableRef("users").as("u");
const auto r = TableRef("roles").as("r");
const auto t = TableRef("teams").as("t");

auto rows = Query(db).select(u, {u["id"].as("user_id"), r["id"].as("role_id"), t["name"]})
    .join(r, u["role_id"] == r["id"])
    .join(t, (r["team_id"] == t["id"]) && (t["active"] == true), Join::LEFT)
    .where(u["active"] == true)
    .perform();
```

`join(table, on, type)` defaults to INNER. Each ON predicate can reference the
new table and any table introduced earlier. For a self-join, give each reference
to the same table a distinct alias. The database resolves unqualified names
in structured joins and reports ambiguous ones. Qualify joined projections
with table references such as `r["name"]`. SQLite can treat an unresolved
bare quoted column such as `"naem"` as a string literal, while a qualified
reference such as `r["naem"]` reports a missing column. Give projections
distinct output names with `.as()` when they share a column name.

`crossJoin(table)` adds a Cartesian product without an ON clause. Passing
`Join::CROSS` to an overload that takes an ON predicate or a column pair fails
at build time. Migrate to `crossJoin(TableRef(...))` for a Cartesian product
or to INNER JOIN to keep a condition from a former CROSS JOIN.

Like `where()`, both `join()` overloads and `crossJoin()` consume the builder.
To extend a named builder, move it and keep the result:

```cpp
s = std::move(s).join(r, u["role_id"] == r["id"]);
```

Joins render in call order. Bindings follow SQL order even if the fluent
calls are arranged differently: JOIN … ON, WHERE, HAVING, then pagination.
`having(OP::Clause)` accepts the same predicates as WHERE and ON. Repeated
`having()` calls replace the predicate, including its bindings.

`Join::RIGHT` emits RIGHT JOIN and lets the driver report unsupported syntax.
SQLite supports RIGHT JOIN starting with [3.39.0](https://sqlite.org/releaselog/3_39_0.html).
For FULL JOIN, use `performSQL()` or `QSqlQuery` with a database that supports it.

The column-pair overload `join("table", {"a", "b"}, type)` is gone: it picked a
side for a name that both tables have, and not always the one you meant. Write
the pair as a predicate and say which one you want:

```cpp
// before: and whose "id" was that, the base one or the joined one?
auto rows = query.select({"id", "some_text", "name"})
    .join("other_table_name", {"some_fkey", "id"}, Join::INNER, true);

// now: the joined table's id, spelled out
const auto entries = TableRef(query.tableName());
const auto objects = TableRef("other_table_name");
rows = query.select(entries, {objects["id"], entries["some_text"], objects["name"]})
    .join(objects, entries["some_fkey"] == objects["id"])
    .orderBy("some_text", Order::ASC)
    .perform();
```

Nothing is looked up for a JOIN: the database resolves every reference exactly
as written. A bare name that both tables have comes back from the database as
an error (`ambiguous column name`), in `select()` and in `where()` alike, which
beats a guess. So next to a JOIN either qualify the shared names with
`table["column"]` or leave them out of the plain string list; a string
projection with names unique among the tables, like
`query.select({"some_text"}).join(objects, ...)`, is fine as it is.
`select()` with no fields still means "every column of my table" and keeps
working with JOINs: those columns are qualified with the table.

### Extras 

```cpp
const auto query = Query("my_table");

auto res = query.select({"*"})   // this means "SELECT * FROM ..." 
            .orderBy("_id", Order::ASC)
            .limit(5)
            .perform();

res = query.select()        // this means "SELECT id, name, ... FROM ...", using table metadata
            .orderBy("_id", Order::ASC)
            .limit(5)
            .perform();

using namespace QSqlBuilder;
const TableRef table(query.tableName());
res = query.select(table, {RawSql("COUNT(*)").as("count")}).perform();
Q_ASSERT(!res.isEmpty());
Q_ASSERT(res.first().toMap().contains("count"));

res = query.select(table, {RawSql("MAX(_id)").as("max_id")}).perform();
```

There possible exist some other hacky ways to use the builder, I just did my best to make sure that the worst you'd get is a query error, reported through the `Query` class (exactly as Qt reports it, receiving from the database itself), all the rest builder classes and helpers are hopefully lightweight enought not to bring any unexpected trouble.

## Building

CMake is the only supported build system.

Requires CMake >= 3.16, a C++17 compiler and Qt 5.15 or Qt 6 with the Core, Sql and Test modules.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.7.2/gcc_64
cmake --build build
ctest --test-dir build --output-on-failure
```

The build exposes the namespaced `QSqlBuilder::QSqlBuilder` target (static library). Configuration options:

- `QSQLBUILDER_BUILD_TESTS` (default `ON`) — build the unit test target.
- `QSQLBUILDER_BUILD_INTEGRATION_TESTS` (default `OFF`) — additionally build the opt-in integration test target.

Verified locally with Qt 5.15.2 and Qt 6.7.2 (MSVC 2019/2022, x64); CI covers the same versions on Linux and Windows (Linux uses Qt 6.7.3: Qt 6.7.2 headers have a GCC >= 12 link bug, see [QTBUG](https://github.com/qt/qtbase/commit/87d8e55dbac41894a12b2cd71ffd796246cae16b), MSVC builds are unaffected).

## Tests

Unit tests (`test/tst_unit.cpp`, CTest name `unit`) need no external database: they check SQL composition directly, and run the builder flows against a disposable SQLite database file created in a temporary directory.

Qt 5.15.2 bundles SQLite 3.33, while `INSERT ... RETURNING` requires SQLite
>= 3.35. On older SQLite builds the execution tests that require RETURNING
skip with a message. Compilation and validation tests still run. The CRUD
tests on SQLite with RETURNING and PostgreSQL assert exact binary round-trips,
including NUL bytes.

Integration tests (`test/tst_builder_test.cpp`, the legacy QtTest suite, CTest name `integration`) target a real PostgreSQL instance and are opt-in and **fail closed**:

1. Build them with `-DQSQLBUILDER_BUILD_INTEGRATION_TESTS=ON`.
2. Point them at a **dedicated, empty (fresh) disposable database whose name starts with `qsqlbuilder`** via environment variables:

```
QSQLBUILDER_TEST_PGHOST, QSQLBUILDER_TEST_PGDB, QSQLBUILDER_TEST_PGUSER   (required)
QSQLBUILDER_TEST_PGPASSWORD, QSQLBUILDER_TEST_PGPORT                      (optional)
```

`QSQLBUILDER_TEST_PGPORT` is applied to *every* connection the suite and the library open (via `Config::setConnectionPort`), so a setup on a non-default port cannot drift onto another server. The driver is always QPSQL.

Without the required variables the suite skips itself. Before running anything it verifies that its setup connection and the library's connection reach the same server and database (a per-run witness row written by the setup connection must be read back through the library connection), refuses to run if any of its tables already exists, creates its own tables and drops them in cleanup; every connection, setup or cleanup error fails the suite loudly instead of being logged and ignored. There are no hard-coded connection parameters, and the suite never reuses or truncates tables it did not create — never point it at a database with data you care about anyway. CI runs this suite against a disposable PostgreSQL 16 container published on a non-default host port (5433), exercising the port setting end to end.

Every Config-based `Query` opens its own connection (see "Connections and lifetime" above), so the suite exercises one connection per `Query` on a real server, plus a borrowed connection shared by several `Query` objects (`test_injected_connection`).

## Requirements

- C++17.
- Qt 5.15 or Qt 6 (Core, Sql; Test for the tests). Verified with Qt 5.15.2 and Qt 6.7.2.
- The library has been functionally tested on PostgreSQL (integration suite) and SQLite (unit suite); other Qt SQL drivers are not covered by tests yet.

## Credits

Extra thanks to Igor Oferkin for the convenient idea of WHERE clauses.

**GL;HF**
