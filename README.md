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

## Requirements

- **C++17** or newer and **CMake 3.16** or newer.
- **Qt 5.15 or Qt 6** with Core and Sql. Building the tests also requires Qt Test.

CI tests Qt 5.15.2 and 6.7.2 on Windows (MSVC), and Qt 5.15.2 and 6.7.3 on Linux (GCC).
Database tests cover SQLite (QSQLITE), PostgreSQL (QPSQL) and SQL Server (QODBC with
Microsoft ODBC Driver 18); see [Tests](#tests) for the verified matrix. Other drivers are unverified.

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

    Query query(db);                             // db is borrowed, not taken over
    auto selected = query.select("my_table", {"id", "name"}).execute();
    if (selected)
        for (const auto& row : selected.rows)
            qDebug() << row.value("name");

    Query another(db);                           // any number of Query objects on one connection,
    QSqlQuery raw = query.executeSql("SELECT 1"); // they share it and its transactions
}                                                // all Query objects are gone here
QSqlDatabase::removeDatabase("my_connection");   // the owner disposes of the connection itself
```

- The connection must be valid, open and belong to the calling thread when `Query` is constructed, otherwise `std::invalid_argument` or `std::runtime_error` is thrown.
- If the connection is closed or removed, execution fails with a connection error. The library never switches to the default connection or reconnects automatically.
- Builders keep a shared reference to the `Query`'s execution context, not to the `Query` object, so a builder stored from a temporary `Query` stays valid:

```cpp
auto pending = Query(db).select("my_table", {"id"}).where(OP::GT("id", 10));
auto rows = std::move(pending).execute().rows;   // fine, the temporary Query is long gone
```

Errors are recorded in that context and read through `lastError()` of a living `Query`, so keep the `Query` in a variable when you need the details.
- `Query` is move-only. A moved-from `Query` may only be destroyed or assigned to; any other call throws `std::logic_error`.
- Use the connection and its builders in the thread that opened it. An operation attempted from another thread reports a connection error.
- To migrate from `Config`, open the connection in the application and pass it to each `Query` as shown above. Queries on the same connection participate in the same transaction. Finish using raw `QSqlQuery` cursors before closing the connection.

### Logging

Nothing is logged until a Qt logging rule asks for it. The library has two categories:

- `qsqlbuilder.sql`, debug level: the SQL template of every statement sent, the raw SQL of
  `executeSql()` included, without the quotes `qDebug()` would put around it. Bound values
  are never logged.
- `qsqlbuilder.transaction`, warning level and on by default: a ROLLBACK that failed after
  an exception in `transact()`, which has no result of its own to report it.

Turn the SQL log on with a rule, in code:

```cpp
QLoggingCategory::setFilterRules("qsqlbuilder.sql.debug=true");
```

The same rule works before the application starts, as the environment variable
`QT_LOGGING_RULES="qsqlbuilder.sql.debug=true"`, or in the `[Rules]` section of a
`qtlogging.ini`:

```ini
[Rules]
qsqlbuilder.sql.debug=true
```

`qsqlbuilder.transaction.warning=false` silences the transaction warning alone, and
`qsqlbuilder.*.debug=false` turns off what other rules turned on. There is no
`Query::setQueryLoggingEnabled()` any more.

### CRUD with an explicit table

Pass the table to each operation on a `Query(db)`.

```cpp
using namespace QSqlBuilder;

Query query(db);
auto users = query.select("users", {"id", "name"})
    .where(OP::EQ("active", true))
    .orderBy(ColumnRef("name"), Order::ASC)
    .execute();
auto created = query.insert("users", {"name", "age"}).values({"Alice", 25}).returning({"id"}).execute();
auto changed = query.update("users").set("name", "Alice")
    .where(OP::EQ("id", 42)).execute();
auto removed = query.deleteFrom("users").where(OP::EQ("id", 42)).execute();
```

In these forms and in `insert(table, fields)`, each string naming a table or
column is one identifier. For example, `"sales.users"` names a table whose
name contains a dot. To specify a schema, pass
`TableRef::qualified({"sales", "users"})` and use column references for SELECT
or INSERT lists. Use `RawSql` for a trusted expression in a structured projection.

`selectAll(table)` emits the table name or its alias followed by `.*`. It
selects the base table's columns even after a JOIN.

```cpp
const auto u = TableRef::qualified({"sales", "users"}).as("u");
const auto r = TableRef::qualified({"sales", "roles"}).as("r");
auto users = query.selectAll(u).join(r, u["role_id"] == r["id"]).execute();
```

### From the table-bound API

The API that bound a `Query` to a table, and took SQL in strings, is gone.
What replaced each part:

| Before | Now |
| --- | --- |
| `Query(db, "users")`, `Query(db, Dialect::PostgreSQL, "users")` | `Query(db)`, `Query(db, Dialect::PostgreSQL)`; each operation takes its table |
| `query.select({"id"})`, `query.select()` | `query.select("users", {"id"})`, `query.selectAll("users")` |
| `query.insert({"name"})` | `query.insert("users", {"name"})` |
| `query.delete_(OP::EQ("id", 1))` | `query.deleteFrom("users").where(OP::EQ("id", 1))` |
| `query.delete_(users)`, for a declared table | `query.deleteFrom(users)`; `update(users)` is as before |
| `query.update(QVariantMap{{"name", "Ann"}})` | `query.update("users").set("name", "Ann")` |
| `Updater("users", QVariantMap{{"name", "Ann"}})` | `Updater(TableRef("users")).set("name", "Ann")` |
| `query.tableName()`, `columnNames()`, `primaryKeyName()`, `tableColumnNames()` | nothing is looked up: name the table and its columns yourself |
| `orderBy("LOWER(name)", Order::ASC)`, `groupBy("DATE(day)")` | `orderBy(RawSql("LOWER(name)"), Order::ASC)`, `groupBy(RawSql("DATE(day)"))` |
| `having("COUNT(*) > 1")` | `having(OP::Clause::trustedSql("COUNT(*) > 1"))` |
| `Inserter("users", {"name"}, "id")`, `Deleter("users", OP::EQ(...))` | `Inserter("users", {"name"})`, `Deleter(TableRef("users")).where(OP::EQ(...))` |
| `OP::Clause("id", "=", "1")` | `OP::EQ("id", 1)`: the value was spliced in as SQL and is bound now; a trusted predicate of your own is `OP::Clause::trustedSql("id = 1")` |

A string that names a column is one identifier everywhere now: `orderBy("u.id")`
sorts by a column called `u.id`. Qualify it as `users["id"]`.

### Step 5: the fluent API and diagnostics

The fifth step of the API work changed these:

| Before | Now |
| --- | --- |
| `Join` and `Order`, classes holding a `Q_ENUM`: `Join::JoinType`, `Order::OrderType`; `QVariant(Join::LEFT).toString()` was `"LEFT"` | `enum class Join`, `enum class Order`; the enumerators are spelled as before, `Join::LEFT` and `Order::DESC`. No metatype spells them any more: `QVariant(Join::LEFT).toString()` is not the keyword, and on Qt 5 it does not compile without `Q_DECLARE_METATYPE`. The library maps each enumerator to its SQL keyword itself |
| `InserterPerformer`, `QSqlBuilder::TypedInserterPerformer` | `RowInserter`, `QSqlBuilder::TypedRowInserter`: the INSERT with at least one row, the state the first `values()` returns |
| `query.update(t).set(...).where(std::move(clause))` and `deleteFrom(t).where(std::move(clause))`, which took a clause by rvalue reference alone | `where(clause)` takes a named clause on every builder, as `having()` and `join()` always did; `std::move` hands it over and leaves it empty |
| `Query::setQueryLoggingEnabled(true)` | a logging rule: `QLoggingCategory::setFilterRules("qsqlbuilder.sql.debug=true")` or `QT_LOGGING_RULES` (see [Logging](#logging)) |
| `std::move(clause)` into a builder, after which the clause still built its predicate | the move hands the clause over for real; the empty clause fails to build wherever it is used next |

The builders stay move-only, and their move operations are `noexcept` now.
Before, they were potentially-throwing by type, although nothing in them
could throw.

### Compiling and binding

`build()` returns a `QSqlBuilder::CompilationResult`, containing either a
`CompiledQuery` with `sql()` and ordered `bindings()`, or a `CompileError`
with a message. The same compiler supplies the statement that `execute()`
prepares and executes, and each statement returns its own result: a
`SelectResult` with `status`, `error` and `rows` from a SELECT, an
`InsertResult` with the `rows` of an explicit `returning()` from an INSERT, and
an `ExecutionResult` with the affected-row count from an UPDATE or a DELETE.
A statement that ran and matched no row is a success with a count of zero; `-1`
means the driver reports no count. `Query::lastError()` and `hasError()` keep
the diagnostics of the connection's context. With the `qsqlbuilder.sql` rule on,
each statement logs its SQL template with the placeholders (see [Logging](#logging)).

Construct a builder directly to inspect its SQL before registering a database:

```cpp
#include "Selector.h"

auto built = Selector("my_table", {"id", "name"})
    .where(OP::EQ("name", QStringLiteral("r.id")))
    .build();
// SELECT "my_table"."id", "my_table"."name" FROM "my_table" WHERE "name" = ?;
// bindings: one QString containing r.id
```

The standalone forms are `Inserter(table, fields).values(row)`,
`Selector(table, fields)`, and `Updater(table)` and `Deleter(table)` with a `TableRef`
(see [Typed UPDATE and DELETE](#typed-update-and-delete)). In `Inserter(table, fields)`
and `Selector(table, fields)` every name is one identifier.
Use a builder from a connected `Query` to call `execute()`. Calling it on a standalone
builder throws `std::logic_error`.

- Predicate arguments, INSERT rows, UPDATE values and pagination counts are
  bound as typed `QVariant`s. Whitespace, Unicode and bytes are passed to Qt
  unchanged. `update(table)` binds its `set()` calls in call order, before
  the WHERE values.
  INSERT binds left to right within each row, in the order of `values()` calls.
- Comparisons, LIKE, BETWEEN and IN follow SQL's NULL semantics: an unknown
  result selects no row. Use `OP::IS_NULL` or `!OP::IS_NULL` to match NULL or
  non-NULL rows. Empty IN compiles to `1 = 0` and empty NOT IN to
  `NOT (1 = 0)`, true for every row. Repeated `where()` calls replace the
  predicate and their bindings.
- A named predicate can be given to any number of builders: `where()`, `having()`
  and `join()` take a clause by value and copy a named one. `std::move` hands the
  clause over and leaves it empty. An empty clause is refused at build time
  wherever it is used, alone or inside a compound condition, so no statement runs
  without its predicate; it is usable again once assigned to.
- `orderBy()`, `groupBy()` and `having()` take no SQL in a string: a string names
  a column, an expression is `RawSql` and a predicate of your own is
  `OP::Clause::trustedSql()`. Supply parameter-free SQL to those two. For a
  statement of your own with values, use `executeSql(sql, bindings)` (see [Raw SQL](#raw-sql-something-too-complex-to-be-generated));
  for placeholders or syntax the driver interprets as bind markers, a caller-managed `QSqlQuery`.
- Use `Clause::build()` to inspect a predicate and its bindings.
- Nothing is looked up for a builder: the caller names every table and column,
  an INSERT asks for no key unless `returning()` names one, and JOINs let the
  database resolve the references.

### Dialect selection

The four standalone CRUD builders use PostgreSQL syntax in `build()`. Pass
`build(QSqlBuilder::Dialect::SQLite)` or `Dialect::SqlServer` to inspect another
dialect without a database. Standalone SQLite compilation assumes 3.39 or
later, which includes `RETURNING` and `RIGHT JOIN`.

`Query(db)` uses the open driver's `dbmsType()` for both `build()` and
execution. If the driver cannot identify the DBMS, construction throws
`std::invalid_argument`. Pass `Query(db, Dialect::PostgreSQL)` or the other
matching dialect to override detection. A driver that identifies an
unsupported DBMS is rejected. QODBC can connect to several engines, so the
driver name alone does not select SQL Server.

| Feature | PostgreSQL | SQLite | SQL Server |
|---|---|---|---|
| Plain INSERT | Yes | Yes | Yes |
| Explicit returned columns | `RETURNING` | `RETURNING` since 3.35 | `OUTPUT INSERTED.<column>` |
| SELECT pagination | `LIMIT` / `OFFSET` | `LIMIT` / `OFFSET`, with `LIMIT -1` for offset alone | `OFFSET ... FETCH NEXT` after a required `orderBy()` (2012 or later) |
| RIGHT JOIN | Yes | Since 3.39 | Yes |

The SQLite runtime version is queried on the first connected build that
requests returned columns or a RIGHT JOIN, then cached in the query context.
SQLite predicate column names and returned column names use backticks so
that an unknown identifier raises an error. SQL Server uses bracket quoting
for structured identifiers. A page on SQL Server fails compilation without
`orderBy()`, because OFFSET/FETCH is valid after ORDER BY only and rows have
no fixed order without it; `TOP` is not generated, a blank sort input is no
order on any dialect, and a negative offset is refused there. SQL Server also
refuses at compile time what the server would reject: more than 1000 rows in
one VALUES list, and more than 2093 bound values in one statement. The 2093 is
the library's conservative budget for a prepared statement, measured on the
tested QODBC configurations against the server's own limit of 2100 parameters,
part of which the driver's call uses.

A limit of QSQLITE, on Qt 5 and Qt 6 alike, reported rather than worked
around: SQLite keeps a BLOB of zero length apart from SQL NULL, but the
driver hands it back as a null `QByteArray` and binds a null `QByteArray` as
SQL NULL. An empty BLOB that is read and bound again unchanged is therefore
stored as NULL. Make the array non-null before binding it again,
`QByteArray("", 0)`, once you know it is a BLOB: select
`CASE WHEN payload IS NULL THEN 1 ELSE 0 END` with the data, or go by the
returned type, `QByteArray` for a BLOB and a null `QString` for SQL NULL. On
Qt 5, `QVariant::isNull()` also reports the empty BLOB as null, because it
follows the array; Qt 6 no longer does, and there the variant is not null
while the array in it is.

### Structured SELECT references

```cpp
using namespace QSqlBuilder;

const auto u = TableRef::qualified({"main", "users"}).as("u");
const auto r = TableRef("roles").as("r");
const auto sameRole = u["role_id"] == r["id"];        // two identifiers
const auto hasName = u["name"] == QStringLiteral("r.id");  // one bound value

auto built = Selector(u, {u["id"].as("user_id"), u["name"]}).where(hasName).build();
auto rows = Query(db).select(u, {u["id"].as("user_id"), u["name"]}).where(hasName).execute().rows;
```

`TableRef(name)`, `ColumnRef(name)`, `table[name]` and `.as(alias)` take
one literal identifier component each, including spaces, dots or double quotes.
Use `qualified({...})` to supply multiple components. The renderer puts double
quotes around each component, doubles embedded quotes and rejects missing,
blank or NUL-containing components at build time. An aliased table qualifies
its columns with the alias. A single-source SELECT also qualifies bare
projection columns, and the names given to `orderBy()` and `groupBy()`, with
the table or its alias. References
and predicates own their inputs and can be reused after the original table
objects are destroyed.

A string that names a table or a column is one identifier, in the shorthand
(`select("users", {"id", "name"})`, `insert(table, fields)`, `orderBy("name")`,
`groupBy("name")`) as in `ColumnRef(name)`: `users.id` is a column called that,
and a qualification is `users["id"]` or `ColumnRef::qualified({"users", "id"})`.
Every column is `selectAll(table)` or `RawSql("*")`. The names are quoted and
preserve case, so use the stored spelling on databases that fold unquoted
names. The `OP` helpers take a structured column, or a plain name or a dotted
path of identifiers, `OP::EQ("u.id", 42)` being `"u"."id" = ?`; a column whose
name contains a literal dot goes in as `OP::IS_NULL(ColumnRef("a.b"))`.

Use `RawSql` for expressions such as `COUNT(*)` (see [Extras](#extras)), or the
[aggregates](#aggregates) for the common functions. For an alias on
a column, use `u["name"].as("display_name")`. The driver supplies the keys in
each result `QVariantMap` and may normalize quoted names. Duplicate keys fail
at build time when the names are known and at execution when the driver
reports duplicates, for example with `*` or a raw expression. Give the
projected columns distinct aliases to keep both values.

### Declared columns

When a table comes up in more than one place, declare it once as a plain
struct and stop retyping the names. `Column.h` has what it needs:

```cpp
#include "Column.h"

using namespace QSqlBuilder;

struct Users {
    explicit Users(QString alias = {})
        : table(aliased("users", alias)) {}

    TableRef table;
    Column<qlonglong> id     {table, "id"};
    Column<QString>   name   {table, "name"};
    Column<QString>   email  {table, "email"};
    Column<qlonglong> roleId {table, "role_id"};
    Column<bool>      active {table, "active"};

    operator TableRef() const { return table; }
};

struct Roles {
    explicit Roles(QString alias = {})
        : table(aliased("roles", alias)) {}

    TableRef table;
    Column<qlonglong> id    {table, "id"};
    Column<QString>   title {table, "title"};

    operator TableRef() const { return table; }
};

const Users u("u");
const Roles r("r");
auto rows = Query(db).select(u, {u.id, u.name.as("user_name"), r.title})
    .join(r, u.roleId == r.id)
    .where(u.active == true && u.id > 100)
    .execute().rows;
```

A `Column<T>` is a `ColumnRef` that also knows its type, so it goes wherever a
reference goes and makes the same SQL. One instance is one table reference:
`Users u("u")` writes `"u"."id"`, `Users()` writes `"users"."id"`, and a
self-join is a second instance with another alias. The `operator TableRef()`
lets the struct stand in for `u.table` in `select()` and `join()`; writing
`u.table` works just as well.

A comparison takes values of the column's type: an integer column the integers
it can hold, a signed value never going into an unsigned column, a `bool`
column only `bool`, a text column strings, a `double` column floating-point
values and integers up to 32 bits. The value may stand on
either side, `100 < u.id` being `u.id > 100`. Whatever the literal was, the
binding carries the column's type: `u.id > 100` binds a `qlonglong`. `in()`
takes a braced list of such values or a `QList<T>`, and `isNull()` is
`OP::IS_NULL`. Columns of the same type, or two integer columns, compare with
each other.

`like()`, `between()`, `notIn()` and `isNotNull()` make clauses of the same kind:

```cpp
const Users u("u");
auto rows = Query(db).select(u, {u.id, u.name})
    .where(u.name.like("Al%")         // "u"."name" LIKE ?, the pattern bound as given
        && u.id.between(100, 200)     // "u"."id" BETWEEN ? AND ?, both bounds inclusive
        && u.roleId.notIn({1, 2})     // NOT ("u"."role_id" IN (?, ?))
        && u.email.isNotNull())       // NOT ("u"."email" IS NULL)
    .execute().rows;
```

`like()` is for a `Column<QString>`; wildcards, escaping and case sensitivity
are yours and the database's. `between()` checks each bound by the comparison
rules and binds both as the column's type. `notIn()` takes the lists `in()`
takes. A matching value wins even when the list also contains NULL: `7 IN (7, NULL)`
is true. Without a match, `8 IN (7, NULL)` and `8 NOT IN (7, NULL)` are both
unknown, so neither selects the row. An empty `notIn({})` matches every row,
including rows with a NULL column; as the only filter of an UPDATE or DELETE
it targets the whole table. The `OP::LIKE`, `OP::BETWEEN`, `OP::NOT_IN` and
`OP::IS_NOT_NULL` helpers take a field name or a `ColumnRef`, and `!` negates
any clause: `!u.id.between(100, 200)` is `NOT ("u"."id" BETWEEN ? AND ?)`.

A value of another type does not compile, `QVariant` included; `OP::EQ(u.id, variant)`
stays for the untyped case. The types are those the Qt SQL drivers bind natively:
`bool`, `int`, `uint`, `qlonglong`, `qulonglong`, `double`, `QString`,
`QByteArray`, `QDate`, `QTime` and `QDateTime`. What the compiler checks is your
C++ side, the names you use and the types you compare with; whether the
database has the column and agrees with the type is still its call, as with
`u["id"]`. `update(u)`, `deleteFrom(u)` and `insert(u, u.name, …)` go through the same
columns (next two sections), and `orderBy()` and `groupBy()` take them too
(see [Grouping, ordering and DISTINCT](#grouping-ordering-and-distinct)).

### Typed UPDATE and DELETE

A declared table is a write target too. `update()` and `deleteFrom()` take the
string, the struct or any `TableRef`, and `set()` assigns through its columns:

```cpp
using namespace QSqlBuilder;

const Users u;
Query query(db);

auto updated = query.update(u)
    .set(u.name, "Alice")
    .set(u.active, true)
    .set(u.roleId, sqlNull)       // a NULL of the column's own type
    .where(u.id == 42)
    .execute();
// UPDATE "users" SET "name" = ?, "active" = ?, "role_id" = ? WHERE "users"."id" = ?;

auto removed = query.deleteFrom(u)
    .where(u.id == 42)
    .execute();
// DELETE FROM "users" WHERE "users"."id" = ?;
```

- A `Column<T>` takes a value by the rules of its comparisons: its own type, an
  integer widened to it, a string literal for text, and `sqlNull` for a typed SQL
  NULL. The binding carries the declared type, so `set(u.id, 42)` binds a
  `qlonglong` and `set(u.roleId, sqlNull)` a NULL `qlonglong`, never an untyped
  `QVariant`. Whether the column may be NULL is for the database to say.
- A value of another type does not compile, with the rule named:

  ```cpp
  query.update(u).set(u.active, 1);              // a bool column takes bool
  query.update(u).set(u.name, 42);               // a text column takes strings
  query.update(u).set(u.id, QVariant(7));        // QVariant is no value of a typed column
  query.update(u).set(u.table["name"], sqlNull); // a plain reference has no type for sqlNull
  ```

- The dynamic form stays, on a declared table too: a plain `ColumnRef` or a name
  takes any `QVariant`, as in `set(u.table["name"], variant)`. That compiles and
  runs, `query.update(u).set("name", "Alice")` included, and it is unchecked: no
  column type is applied, and nothing before the database says that `name` is a
  column of `u`. For the static check use the declared column,
  `.set(u.name, "Alice")`. For a typed column with an untyped value, pass it as a
  plain reference, as `OP::EQ` does for a comparison:
  `set(QSqlBuilder::ColumnRef(u.id), variant)`. A plain reference never takes
  over a typed column, and it takes no `sqlNull`: without a type it binds a typed
  NULL `QVariant` the explicit way, `QVariant(QMetaType::fromType<QString>())` on
  Qt 6 or `QVariant(QVariant::String)` on Qt 5.15.
- SET renders in call order with unqualified names, and its values bind before the
  WHERE ones. Each identifier component is quoted for the dialect, the target as
  well: `UPDATE "app"."users" SET "name" = ?`, or `[app].[users]` and `[name]` on
  SQL Server.
- The build refuses, on every dialect, an aliased target (`Users("u")`), a column
  of another table reference (a column keeps the alias it was made through, so
  `Roles("users").title` is not a column of `users`), a column assigned twice and
  an UPDATE with nothing to set. Twice is by the engine's own rule for names:
  `name` and `NAME` are one column on SQLite, which folds ASCII case and would
  have kept the second value in silence, and two on PostgreSQL. A bare
  `ColumnRef("name")` is the database's to resolve.
- Without `where()` both statements fail compilation until `allRows()` allows the
  whole table: `query.deleteFrom(u).allRows()` is `DELETE FROM "users";`. A refused
  write reports `ExecutionResult::Status::CompileError` and leaves the data intact.

The standalone builders compile offline: `Updater(u).set(u.name, "Alice").allRows().build(Dialect::SqlServer)`
is `UPDATE [users] SET [name] = ?;`, and `build()` alone is PostgreSQL.

### Dynamic and typed INSERT

For dynamic INSERT, pass a table and a list of column names or references.
Each `values()` takes a `QVariantList`, so repeated calls insert multiple rows
in one statement. Use `returning()` to request result columns.

`insert()` returns an `Inserter`, which takes `values()` alone; the first row
turns it into a `RowInserter`, where `values()`, `returning()`, `build()` and
`execute()` are. Nothing can be built or run before that first row, and a
`RowInserter` cannot be made in any other way: its constructor from an
`Inserter` is private.

```cpp
using namespace QSqlBuilder;

Query query(db);
auto result = query.insert("users", {"name", "role_id"})
    .values({"Alice", 42}).values({"Bob", 17}).returning({"id"}).execute();

const TableRef table("users");
auto other = query.insert(table, {table["name"], table["role_id"]})
    .values({"Eve", 19}).returning({table["id"]}).execute();
```

`insert(u, u.name, u.age)` is typed when `name` and `age` are declared
`Column<T>` members. It checks row arity and types at compile time, and
`sqlNull` takes its type from the column. `insert(u, {u.name, u.age})`
selects the dynamic overload: the list holds `ColumnRef` values and loses the
declared column types. Each row is a `QVariantList`. The builder checks arity
at build time, the database checks value compatibility, and a typed NULL is
passed as a typed `QVariant`.

### Typed INSERT

A declared table names the fields of an INSERT, and their types check every row:

```cpp
using namespace QSqlBuilder;

const Users u;
Query query(db);

auto result = query.insert(u, u.name, u.active, u.roleId)
    .values("Alice", true, 42)
    .values("Bob", false, sqlNull)
    .returning({u.id, u.name})
    .execute();
// INSERT INTO "users" ("name", "active", "role_id") VALUES (?, ?, ?), (?, ?, ?) RETURNING "id", "name";
```

- The columns are `Column<T>` members in the order given, which is the order of
  the fields; declare the ones you use. Every `values()` takes one value per
  column by the rules of the column's comparisons: its own type, an integer
  widened to it, a string literal for text, and `sqlNull` for a typed NULL. The
  binding carries the declared type. The chain without `returning()` is a plain
  INSERT.
- A wrong arity or a value of another type does not compile, for any row. The
  rule is the message, and the instantiation names the position: `Counts<3, 2>`
  is three columns and two values, `ValueMismatch<1, bool, int>` an `int` where
  the second column takes `bool`.

  ```cpp
  query.insert(u, u.name, u.active, u.roleId).values("Alice", true);              // Counts<3, 2>
  query.insert(u, u.name, u.active, u.roleId).values("Alice", true, 42)
         .values("Bob", 7, false);                                                 // ValueMismatch<1, bool, int>
  query.insert(u, u.name, u.active, u.roleId).values(QVariant("Alice"), true, 42); // QVariant is no value of a typed column
  query.insert(u);                                                                 // no column
  query.insert(u, "name");                                                         // a name where a column goes
  query.insert(u, u.name).build();                                                 // nothing to build before values()
  ```

- Two states, `Inserter` and `RowInserter`: before the first `values()` there
  is nothing to build or run; after it, `values()`, `returning()`, `build()` and
  `execute()`, and no `perform()`. The statement is the non-template
  `Inserter`'s, composed rather than copied: the dialects, `RETURNING` and
  `OUTPUT INSERTED`, the limits and the execution are the ones described under
  [Insert](#insert), with the target and the fields quoted and the fields named
  without qualifiers. `TypedRowInserter` is reached the same way: its only
  constructor is private, so the first `values()` is the one way to it.
- The build refuses, on every dialect, an aliased target, a field of another
  table reference (an alias spelled like the target included), a field named
  twice, by ASCII case on SQLite, and a returned column that is not the
  target's or is listed twice; `returning({})` is refused as the string form
  is. A refused build leaves the data intact.
- `returning({u.id, u.name})` takes column references, and the result is keyed
  by their names as before, with no typed mapping. Where the engine cannot
  return columns, an old SQLite, that is what the build says first.
- `insert("users", {"name", "active"})` keeps its meaning: a template cannot
  be deduced from a braced list, and a `QStringList` argument stays with the
  string-list overload, named or not, as does a `QList<QString>` on Qt 5,
  which converts to one there.

The standalone form compiles offline:
`TypedInserter(u, u.name, u.active).values("Alice", true).build(Dialect::SqlServer)`
is `INSERT INTO [users] ([name], [active]) VALUES (?, ?);`.

### Raw SQL (something too complex to be generated)

```cpp
const auto query = Query(db);
QSqlQuery q = query.executeSql("SELECT _id, name FROM my_table LIMIT 3;"); // keep query alive while q is used
```

Values are bound, not spliced into the SQL: hand them over as `QVariant`s, one per `?` and in that order, and the statement is prepared and bound like the compiled CRUD.

```cpp
const auto query = Query(db);
QSqlQuery recent = query.executeSql(
    "WITH recent AS (SELECT * FROM events WHERE created_at > ?) "
    "SELECT * FROM recent WHERE camera_id = ?",
    {since, cameraId});
while (recent.next()) { /* ... */ }
```

Same connection, same `lastError()` and same transactions as the overload without values: a failed `prepare()` or `exec()` is recorded, and `transact()` rolls back on it. The SQL is trusted and not parsed: keep it to one statement with positional `?` placeholders, and bind a NULL with the type of its column, as [SQL Server through QODBC](#sql-server-through-qodbc) shows. Should be something *really* complex, then use a plin QSqlQuery, as usually, the connection would be already configured.

### Select

```cpp
auto res = Query(db)
                .select("my_table", {"id", "name"})
                .where(OP::EQ("some_field", "some_value") && OP::LE("id", 1234))
                .orderBy("id", Order::DESC)
                .limit(3)
                .offset(20)
                .execute();

res = Query(db)
        .select("my_table", {"id", "name", "guid"})
        .where(OP::IN("id", {23, 55, 66, 77}) || !OP::IS_NULL("some_key"))
        .orderBy("id", Order::ASC)
        .execute();
if (res)                                     // succeeded(): a failed SELECT has an error instead
    for (const auto& row : res.rows)
        qDebug() << row.value("name");
else
    qWarning() << res.error.text();
```
The result is a `QSqlBuilder::SelectResult` with `status`, `error` and `rows`, a `QList<QVariantMap>` keyed by column name or projection alias. A SELECT that ran and matched nothing succeeds with an empty `rows`, so an empty `rows` is no error; `LIMIT 1` too gives a collection of at most one row, never a scalar. Keys come from the driver. QSQLITE can strip double quotes from a column name in the result metadata. Use an explicit alias such as `table["quoted\"name"].as("quoted_name")` for a stable key in that case.

NOTE: the WHERE part is implemented cpp-style, it generates lots of braces, but that is how your natural cpp logic is being translated into SQL without surprising permutations. Order of the calls does not matter, except for joins. That WHERE clauses are used by all the generators internally.

### Delete

```cpp
const auto query = Query(db); // yeah, you can have a variable
const auto result = query.deleteFrom("my_table").where(OP::EQ("id", 11)).execute();
if (!result)
    qWarning() << result.error.text();   // not executed: compile, connection, prepare or execution
                                          // failure, or the transaction had already failed
else if (result.rowsAffected == 0)
    qInfo() << "no such row";            // executed fine, nothing matched
else if (result.rowsAffected < 0)
    qInfo() << "deleted, count unknown"; // executed fine, the driver reports no count
else
    qInfo() << result.rowsAffected << "row(s) deleted";
```

Pretty simple. `execute()` returns an `ExecutionResult`: the affected-row
count, zero included, or the error; `-1` is an unknown count, one the driver
does not report. A write that matched no row is a success, not an error. The clause is
mandatory: deleting every row takes an explicit one, for example
`query.deleteFrom("my_table").where(OP::Clause::trustedSql("1 = 1"))`. Over a declared table
`deleteFrom(u)` takes the clause from `where()` and `allRows()` is the explicit
whole-table form (see [Typed UPDATE and DELETE](#typed-update-and-delete)).
 
### Update

```cpp
const auto updated = query
    .update("my_table").set("descr", "OLOLOLO")
    .where(OP::LE("id", 100500))
    .execute();
Q_ASSERT(updated.rowsAffected > 0);

const auto all = query.update("my_table").set("descr", "OLOLOLO").allRows().execute();
```

Same `ExecutionResult` as DELETE: zero rows affected is a success, apart from
errors. An UPDATE without `set()` fails compilation.
An UPDATE without `where()` rewrites the whole table, so it fails compilation
too until `allRows()` allows exactly that. `set()` takes a column name, one
identifier, or a reference, and binds in call order before the WHERE values;
`update(u)` over a declared table assigns through its columns the same way (see
[Typed UPDATE and DELETE](#typed-update-and-delete)):

### Insert

Over a declared table, `insert(u, u.name, u.active)` checks every value against
its column at compile time (see [Typed INSERT](#typed-insert)); the forms below
take names and `QVariant`s.

Use `execute()` for an INSERT with a status and native Qt values:

```cpp
Query users(db);
auto plain = users.insert("users", {"name"}).values({"Alice"}).execute();
auto returned = users.insert("users", {"name"}).values({"Bob"}).values({"Eve"})
                    .returning({"id", "name", "created_at"}).execute();
if (returned.succeeded())
    for (const auto& row : returned.rows)
        qInfo() << row.value("id");
else
    qWarning() << returned.error.text();
```

`InsertResult` reports `status`, `error`, `rowsAffected` (`-1` if the driver
cannot report it) and `rows`. Check `succeeded()` for
the outcome. An ordinary INSERT needs no primary key, asks for none and yields
an empty `rows` list. `returning()` takes distinct column names, quotes them as
identifiers, and preserves their driver-supplied `QVariant` types and SQL NULLs.
Returned rows have no guaranteed correspondence to the order of `values()`
calls. An unsupported request fails compilation before the write.

`returning({"id"})` is also the way to get a generated key: nothing else asks
for one. The drivers' `lastInsertId()` is not consulted, as it reports a value
of the connection or the session that another statement may have produced:
QSQLITE the last rowid, QPSQL the most recent sequence value, and QODBC
`SELECT @@IDENTITY`, the last identity of the whole session.
[SQLite rowid API](https://www.sqlite.org/c3ref/last_insert_rowid.html) · [QPSQL implementation](https://codebrowser.dev/qt6/qtbase/src/plugins/sqldrivers/psql/qsql_psql.cpp.html#740)
`rowsAffected` is `-1` when the driver cannot report a count, as QODBC cannot
for an INSERT that returned columns.

The standalone `Inserter(table, fields).values(row).returning({"id"})` compiles the
same statement offline, with `build(dialect)` for the other engines' syntax:
`RETURNING` on PostgreSQL and SQLite 3.35+, and `OUTPUT INSERTED` on SQL Server.

### Transactions

Here's an example adapted from the project's self-test. It uses `<stdexcept>` for `std::runtime_error`.

```cpp
auto query = Query(db);

const QString GOOD_NAME {"GOOD_TRANSACTION"};

const auto committed = query.transact([&]{ // don't use default capture in real project
    const auto inserted = query
            .insert(TARGET_TABLE, {"_otype", "guid", "name"})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .returning({"_id"})
            .execute();

    if (!inserted || inserted.rows.size() != 2)
        throw std::runtime_error("Expected two inserted rows");

    const auto deleted = query.deleteFrom(TARGET_TABLE).where(OP::EQ("_id", inserted.rows.first().value("_id"))).execute();
    Q_ASSERT(deleted.succeeded());
    Q_ASSERT(deleted.rowsAffected == 1);
    Q_ASSERT(!query.hasError());
});
bool ok = committed.committed();
Q_ASSERT(ok);

// The transaction has committed. Let's check there's only one of our two records left.
const auto check1 = query.selectAll(TARGET_TABLE).where(OP::EQ("name", GOOD_NAME)).execute();
Q_ASSERT(check1);
Q_ASSERT(check1.rows.count() == 1);
```

Want to see it roll back? Let's try breaking the same transaction in two different ways.
The table in the self-test has an integer primary key called `_id`. We'll insert two
rows and then try to give them both the same ID.

`transact()` returns a `TransactionResult`, so we can also see what went wrong.

```cpp
const auto marker = QUuid::createUuid().toString();
const auto result = query.transact([&] {
    const auto inserted = query.insert(TARGET_TABLE, {"_otype", "guid", "name"})
        .values({33, QUuid::createUuid().toString(), marker})
        .values({33, QUuid::createUuid().toString(), marker})
        .returning({"_id"})
        .execute();

    if (!inserted || inserted.rows.size() != 2)
        throw std::runtime_error("Expected two inserted rows");

    const auto first = inserted.rows.first().value("_id");
    const auto last = inserted.rows.last().value("_id");

    // Oops! The first row already has this ID.
    query.update(TARGET_TABLE).set("_id", first).where(OP::EQ("_id", last)).execute();
});

if (!result)
    qWarning() << result.error.text();

Q_ASSERT(result.status == QSqlBuilder::TransactionStatus::RolledBack);

// Did either row survive?
const auto remaining = query.select(TARGET_TABLE, {"_id"}).where(OP::EQ("name", marker)).execute();
Q_ASSERT(remaining);
Q_ASSERT(remaining.rows.isEmpty());
```

The database rejects the UPDATE because the primary key must be unique.
Now run the example again with just the UPDATE line changed to

```cpp
query.update({}).where(OP::EQ("_id", last)).execute();
```

This time there's nothing to put in the SET clause, so the builder rejects the
UPDATE before it reaches the database. In both runs the INSERT succeeded,
but the rollback undid it. Compare `result.error.text()` to see which check failed.

- All builders on the same connection participate. The first failure blocks further statements through the library and triggers a rollback attempt. Errors from a caller-managed `QSqlQuery` aren't tracked.
- A nested call on the same connection returns `BeginFailed` without running its callback. The outer transaction continues.
- If an operation or COMMIT fails, check `result.error` for the cause and `result.rollbackError` if the rollback also failed.
- If the callback throws, the library attempts a rollback and rethrows the exception.
- The callback is taken by value: a named lambda or `std::function` runs as well as a temporary, and a named one can run again.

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
    .execute().rows;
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
`Join::CROSS` to `join()` fails at build time: use `crossJoin(TableRef(...))`
for a Cartesian product, or INNER JOIN to keep a condition.

`Join` and `Order` are `enum class`es whose enumerators keep their spelling,
`Join::LEFT` and `Order::DESC`. The library maps each to its SQL keyword; a
value that is none of them, cast from an integer, fails at build time on
every dialect instead of reaching the database.

Like `where()`, `join()` and `crossJoin()` consume the builder.
To extend a named builder, move it and keep the result:

```cpp
s = std::move(s).join(r, u["role_id"] == r["id"]);
```

Joins render in call order. Bindings follow SQL order even if the fluent
calls are arranged differently: JOIN … ON, WHERE, HAVING, then pagination.
`having(OP::Clause)` accepts the same predicates as WHERE and ON. Repeated
`having()` calls replace the predicate, including its bindings.

On a connected SQLite database, `Join::RIGHT` fails compilation before
[SQLite 3.39.0](https://sqlite.org/releaselog/3_39_0.html).
For FULL JOIN, use `executeSql()` or `QSqlQuery` with a database that supports it.

The column-pair overload `join("table", {"a", "b"}, type)` is gone: it picked a
side for a name that both tables have, and not always the one you meant. Write
the pair as a predicate and say which one you want:

```cpp
using namespace QSqlBuilder;

// Once upon a time: .join("other_table_name", {"some_fkey", "id"}, Join::INNER, true)
// and whose "id" was that, the base one or the joined one?
const auto query = Query(db);
const auto base = TableRef(QStringLiteral("my_table"));
const auto other = TableRef("other_table_name");

auto rows = query.select(base, {other["id"], base["some_text"], other["name"]})
    .join(other, base["some_fkey"] == other["id"])
    .orderBy("some_text", Order::ASC)
    .execute().rows;
```

Nothing is looked up for a JOIN: the database resolves every reference exactly
as written. A bare name that both tables have comes back from the database as
an error (`ambiguous column name`), in `select()` and in `where()` alike, which
beats a guess. So next to a JOIN either qualify the shared names with
`table["column"]` or leave them out of the plain string list; a string
projection with names unique among the tables, like
`query.select("my_table", {"some_text"}).join(other, ...)`, is fine as it is.
`selectAll(table)` is every column of the base table, JOINs or not: it renders
`"table".*`.

A bare reference next to a JOIN is quoted so that the database has to resolve
it: with backticks on SQLite, where an unknown name in double quotes can read
as a string literal, and a misspelled `groupBy()` or `orderBy()` term would
group or sort by a constant of that text without a word. This covers
projections, aggregate arguments and the two kinds of term; a qualified
reference, an alias and `RawSql` are as they were, and nothing changes on
PostgreSQL and SQL Server, whose quotes are strict already.

### Grouping, ordering and DISTINCT

`orderBy()` and `groupBy()` take a column reference, a declared column included,
quoted and qualified like a projection:

```cpp
const Users u("u");
auto grouped = Query(db).select(u, {u.roleId, u.active, RawSql("COUNT(*)").as("total")})
    .groupBy(u.roleId).groupBy(u.active)
    .orderBy(u.roleId, Order::ASC).orderBy(u.active, Order::DESC)
    .execute().rows;
// SELECT "u"."role_id", "u"."active", COUNT(*) AS "total" FROM "users" AS "u"
// GROUP BY "u"."role_id", "u"."active" ORDER BY "u"."role_id" ASC, "u"."active" DESC;

auto roles = Query(db).select(u, {u.roleId}).distinct().orderBy(u.roleId, Order::ASC).execute().rows;
// SELECT DISTINCT "u"."role_id" FROM "users" AS "u" ORDER BY "u"."role_id" ASC;
```

A term of `orderBy()` or `groupBy()` is a column reference, a declared column
included, a name or a trusted expression. A name is one identifier:
`orderBy("name", Order::ASC)` quotes it and, when nothing is joined, qualifies it
with the table, as a projection is; an expression goes in as `RawSql`. A blank
term is refused at build time. Repeated `orderBy()` and `groupBy()` calls
accumulate: each appends its terms in call order, and each sort keeps its own
direction. Neither adds a binding, and `where()` and `having()` keep replacing
their predicate. `distinct()` is `SELECT DISTINCT`, and a second call changes
nothing. On SQL Server a page still needs an `orderBy()` term first.

Sorting by SQL that used to go in as a string:

```cpp
// Once upon a time: .orderBy("LOWER(name)", Order::ASC).groupBy("DATE(created_at)")
//                   .having("COUNT(*) > 1")
Query(db).select("events", {"day", "kind"})
    .groupBy(RawSql("DATE(created_at)"))     // an expression: trusted SQL, no bind marker
    .orderBy(RawSql("LOWER(day)"), Order::ASC)
    .having(COUNT() > 1);                    // a structured clause; one of your own is
                                             // OP::Clause::trustedSql("COUNT(*) > 1")

Query(db).select("users", {"id", "name"}).orderBy("name", Order::ASC);
// SELECT "users"."id", "users"."name" FROM "users" ORDER BY "users"."name" ASC;
```

### Aggregates

`COUNT()`, `COUNT(column)`, `COUNT_DISTINCT(column)`, `SUM(column)`, `AVG(column)`, `MIN(column)`
and `MAX(column)` are projections, with or without `.as(alias)`; the first one, without a column,
is `COUNT(*)`. They take a `ColumnRef` or a declared column, rendered as the projection's
references are, and `COUNT_DISTINCT` is `COUNT(DISTINCT column)`, apart from `distinct()`. In
`having()` an aggregate compares with a bound value, and as an `orderBy()` term it orders the
groups:

```cpp
const Users u("u");
auto roles = Query(db).select(u, {u.roleId, COUNT().as("users"), AVG(u.id).as("mean_id")})
    .where(u.active == true)
    .groupBy(u.roleId)
    .having(COUNT() >= 2 && AVG(u.id) > 100)
    .orderBy(AVG(u.id), Order::DESC)
    .execute().rows;
// SELECT "u"."role_id", COUNT(*) AS "users", AVG("u"."id") AS "mean_id" FROM "users" AS "u"
// WHERE "u"."active" = ? GROUP BY "u"."role_id" HAVING (COUNT(*) >= ?) AND (AVG("u"."id") > ?)
// ORDER BY AVG("u"."id") DESC;
```

The six comparisons take the aggregate on the left and the value on the right, and compose
with `&&`, `||`, `!` and the other predicates. A WHERE, a JOIN ON predicate, an UPDATE and a
DELETE refuse an aggregate at build time, wherever it stands in the grouping: the rows are
not grouped there. Which column fits which function, and what comes back in the `QVariant`,
is the database's; `RawSql("COUNT(*)")` stays for anything else, and without an alias the
driver names the column. A project with `MIN(a, b)` and `MAX(a, b)` macros of its own, or from
`<sys/param.h>`, reaches the two through their parenthesized names, `(QSqlBuilder::MIN)(column)`
and `(QSqlBuilder::MAX)(column)`; the macros stay as they are.

### SQL Server through QODBC

QODBC reports the DBMS, so `Query(db)` resolves the SQL Server dialect from an
open connection; the driver name alone never selects it. Pass a connection
string. Driver 18 encrypts by default: trust the server certificate for a
disposable server, or configure TLS for a real one.

```cpp
QSqlDatabase db = QSqlDatabase::addDatabase("QODBC", "mssql");
db.setDatabaseName("DRIVER={ODBC Driver 18 for SQL Server};SERVER=host,1433;"
                   "DATABASE=db_name;UID=user;PWD=password;TrustServerCertificate=yes;");
if (!db.open())
{
    qWarning() << db.lastError().text();
    return;   // a Query over a closed connection is refused at construction
}
Query users(db);
auto row = users.insert("users", {"name"}).values({"Alice"}).returning({"id"}).execute();
// INSERT INTO [users] ([name]) OUTPUT INSERTED.[id] VALUES (?);
auto page = users.select("users", {"id", "name"}).orderBy("id", Order::ASC).offset(20).limit(10).execute().rows;
// SELECT [users].[id], [users].[name] FROM [users] ORDER BY [users].[id] ASC OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;
```

Verified on SQL Server 2022 with Microsoft ODBC Driver 18 ([matrix](#tests)):
bracketed identifiers, `INNER`/`LEFT`/`RIGHT`/`CROSS JOIN`, compound `WHERE`,
pagination, transactions with rollback, single and multi-row INSERT with and
without `OUTPUT`, and issue #1: a `QByteArray` with NUL bytes reaches
`varbinary(max)` as a bound binary parameter and comes back byte for byte. So
do typed NULLs, Unicode and long text, `QDateTime` with milliseconds, `bool`,
`int` and 64-bit integers.

Limits of the engine and the driver, reported rather than worked around:

- **NULL needs a type.** QODBC binds an untyped `QVariant()` as a `varbinary`
  NULL and a typed NULL with its own kind. SQL Server refuses the first for
  `date`, `time` and `datetime2` columns and the second for a column of another
  kind: bind `QVariant(QMetaType::fromType<QString>())` for a text column,
  `QVariant(QMetaType::fromType<QByteArray>())` for a binary one, and so on.
- **A blob is not found by value.** QODBC types a bound `QByteArray` as
  `image`, which SQL Server cannot compare with `varbinary(max)`:
  `OP::EQ("payload", bytes)` is a server error. Find the row by another column,
  or write the comparison in SQL you supply.
- **`QTime` has whole seconds.** QODBC binds and reads it through
  `TIME_STRUCT`. A Qt 5.15 QODBC does not know the `time` type and returns a
  SQL Server `time` column as 12 raw bytes: use `datetime2` or convert in SQL.
- **OUTPUT needs a plain target.** The server refuses `OUTPUT` without `INTO`
  while the table has an enabled trigger for that statement, an INSERT trigger
  for an INSERT; the plain INSERT is unaffected.
- **No name for an unnamed expression.** QODBC names an unaliased projection
  expression with an empty string, and two of them fail as duplicate result
  names. Alias expressions with `.as()`.
- **The deprecated driver.** The `SQL Server` driver shipped with Windows (the
  one in the message of issue #1) carries strings, blobs, numbers and
  `datetime2` parameters, but cannot bind `QDate` or `QTime` and returns
  `date`, `time` and `datetime2` columns as text. Microsoft ODBC Driver 17 or
  18 is the supported one.

### Extras 

```cpp
const auto query = Query(db);

using namespace QSqlBuilder;
const TableRef table(QStringLiteral("my_table"));

auto res = query.selectAll(table)   // SELECT "my_table".* FROM "my_table"
            .orderBy("_id", Order::ASC)
            .limit(5)
            .execute().rows;

res = query.select(table, {RawSql("COUNT(*)").as("count")}).execute().rows;
Q_ASSERT(!res.isEmpty());
Q_ASSERT(res.first().contains("count"));

res = query.select(table, {RawSql("MAX(_id)").as("max_id")}).execute().rows;
```

There possible exist some other hacky ways to use the builder, I just did my best to make sure that the worst you'd get is a query error, reported through the `Query` class (exactly as Qt reports it, receiving from the database itself), all the rest builder classes and helpers are hopefully lightweight enought not to bring any unexpected trouble.

## Building

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.7.3/gcc_64
cmake --build build
(cd build && ctest --output-on-failure)
```

The build exposes the namespaced `QSqlBuilder::QSqlBuilder` target (static library). Configuration options:

- `QSQLBUILDER_BUILD_TESTS` (default `ON`) — build the unit test target.
- `QSQLBUILDER_BUILD_INTEGRATION_TESTS` (default `OFF`) — additionally build the opt-in integration test target.

## Tests

| Test environment | Qt driver | ODBC driver | Database version |
|---|---|---|---|
| Windows, Qt 5.15.2 | QSQLITE | | SQLite 3.33.0 |
| Windows, Qt 6.7.2 | QSQLITE | | SQLite 3.46.0 |
| Linux CI, Qt 6.7.3 | QPSQL | | PostgreSQL 16 |
| Windows, Qt 6.7.2 | QODBC | Microsoft ODBC Driver 18.7 | SQL Server 2022, 16.0.4335 |
| Windows, Qt 5.15.2 | QODBC | Microsoft ODBC Driver 18.7 | SQL Server 2022, 16.0.4335 |
| Windows, Qt 6.7.2 and 5.15.2 | QODBC | deprecated `SQL Server` driver, SQLSRV32 10.00 | SQL Server 2022, without the date and time value cases |
| Linux, Qt 6.4.2 and 5.15.13, Ubuntu 24.04 | QODBC | Microsoft ODBC Driver 18.7 | SQL Server 2022, 16.0.4335 |
| Linux CI, Qt 6.7.3 | QODBC | Microsoft ODBC Driver 18.7.2.1 | SQL Server 2022, 16.0.4335 |

SQL Server ran in the `mcr.microsoft.com/mssql/server:2022-latest` container (Developer Edition, CU28).

The `unit`, `prepared` and `regression` tests run without an external server. They use disposable SQLite databases. Tests that need successful `INSERT ... RETURNING` skip on SQLite versions before 3.35. The insert result regression also checks refusal before a write on older SQLite.

The `regression` suite is data-driven: it pins the exact compiled SQL, the ordered typed bindings of nested clauses, UPDATE+WHERE, the typed `set()` UPDATE and `DELETE` of a declared table, and multi-row INSERT (and proves its comparison rejects a wrong binding order), and round-trips Unicode/quotes/whitespace, blobs with NUL bytes, typed NULLs, dates/times, booleans and 64-bit values through the prepared CRUD paths. The typed writes and the typed insert round-trip on every engine too: a typed NULL stored and found again, NOT NULL left to the engine's error, returned rows read by key, and the data intact after each refused build. For SQL Server it also pins the generated T-SQL and its compile-time refusals without a database, and runs JOIN, pagination, transaction, limit and binary ([#1](https://github.com/MasterAler/qsqlbuilder/issues/1)) smoke tests on the configured server.

Its PostgreSQL rows are opt-in through the same `QSQLBUILDER_TEST_PG*` variables as the integration suite below and skip with a message when they are not set. Its SQL Server rows are opt-in through `QSQLBUILDER_TEST_MSSQL_ODBC`, a full ODBC connection string, and `QSQLBUILDER_TEST_MSSQL_DB`, the disposable `qsqlbuilder*` database it targets. Both external targets must be dedicated disposable databases whose names start with `qsqlbuilder`; the suite verifies it reached the named database, creates and drops its own uniquely named tables and never reuses existing ones.

The SQL Server rows need Microsoft ODBC Driver 17 or 18. Through the deprecated `SQL Server` driver the date and time value cases skip with a message and everything else runs. A disposable server bound to localhost, and the variables for it:

```sh
docker run -d --name qsqlbuilder-mssql -e ACCEPT_EULA=Y -e MSSQL_PID=Developer \
    -e MSSQL_SA_PASSWORD='<strong password>' -p 127.0.0.1:14333:1433 mcr.microsoft.com/mssql/server:2022-latest
docker exec qsqlbuilder-mssql /opt/mssql-tools18/bin/sqlcmd -S localhost -U sa -P '<strong password>' -C \
    -Q "CREATE DATABASE qsqlbuilder_it"
```

```
QSQLBUILDER_TEST_MSSQL_ODBC=DRIVER={ODBC Driver 18 for SQL Server};SERVER=127.0.0.1,14333;DATABASE=qsqlbuilder_it;UID=sa;PWD=<strong password>;TrustServerCertificate=yes;
QSQLBUILDER_TEST_MSSQL_DB=qsqlbuilder_it
```

The CI job `integration-sqlserver` runs the same rows against a SQL Server 2022 service container.

`QDateTime` through QPSQL ([#39](https://github.com/MasterAler/qsqlbuilder/issues/39)): the driver sends every value as a UTC instant. Use `timestamptz` for a point in time; it comes back as the same instant in any client zone. A `timestamp without time zone` column keeps only the wall clock of that instant in the server's session time zone, and before Qt 6.8 the driver reads that text back as local time, so it survives only where the client's zone is the session zone. For a wall clock that must not move, bind it as text. Qt 6.8.0 returns every `timestamptz` value as an invalid `QDateTime`; use a later 6.8 release.

The optional PostgreSQL suite (`integration`) uses QPSQL.

1. Build them with `-DQSQLBUILDER_BUILD_INTEGRATION_TESTS=ON`.
2. Point them at a **dedicated, empty (fresh) disposable database whose name starts with `qsqlbuilder`** via environment variables:

```
QSQLBUILDER_TEST_PGHOST, QSQLBUILDER_TEST_PGDB, QSQLBUILDER_TEST_PGUSER   (required)
QSQLBUILDER_TEST_PGPASSWORD, QSQLBUILDER_TEST_PGPORT                      (optional)
```

The suite skips if required settings are missing. It checks that both connections reach the same database, refuses existing test tables and drops its own tables during cleanup.

## Credits

Extra thanks to Igor Oferkin for the convenient idea of WHERE clauses.

**GL;HF**
