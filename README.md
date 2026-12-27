# QSqlBuilder

A small C++ library, built over Qt, that provides rapid building & executing of SQL queries, hiding raw query text.

### What is it? What for?

Well, here is a simple & easy-to-use (I hope!) SQL query builder using Qt's types and database interaction classes.
It uses all the same QSqlDatabase, QSqlQuery, etc., but you'll be saved the effort of writing 100500 strings with SQL (*and hunting down typos in each of them*) in your sources.
There are Doxygen comments in the headers, and the [tests](test) double as usage examples.

For more sophisticated queries you might prefer something like the excellent [sqlpp11](https://github.com/rbock/sqlpp11), but sometimes you *just don't need that much*. That's where a small builder can save you some time.

When could a thing like this come in handy?

* You are writing a small Qt backend (whatever reason there be, ex.: small application service with API, that was my case)
* Your Qt client is small and doesn't need a real ORM (ex.: SQLite used)
* You need code mocking or *fast implementing* of smth.
* You are going to change your database structure a lot later and that's where a good C++ ORM will bring you pain

In other languages there exist reflection, LINQ (in C#) and other conveniences. But in C++ a small custom builder can help instead.
Basic CRUD is here. By "create" I mean INSERT, so you still get to write your own CREATE TABLE.

## Requirements

- **C++17** or newer and **CMake 3.16** or newer.
- **Qt 5.15 or Qt 6** with Core and Sql. Building the tests also requires Qt Test.

CI tests Qt 5.15.2 and 6.7.2 on Windows (MSVC), and Qt 5.15.2 and 6.7.3 on Linux (GCC).
Database tests cover SQLite (QSQLITE), PostgreSQL (QPSQL) and SQL Server (QODBC with
Microsoft ODBC Driver 18); see [Tests](#tests) for the verified matrix. Other drivers are unverified.

Already have Qt? Use [CMake](#using-it-from-your-own-project) or
[Conan 2](docs/conan.md). If you get Qt from vcpkg, see the
[overlay port](docs/vcpkg.md#the-source-pin) and check which version it builds.

## Where do I start?

* [Try it with SQLite](#try-it-with-sqlite) or [build the library](#building)
* [Pass in a connection](#connections-and-lifetime) and [write a few queries](#crud-with-an-explicit-table)
* [Inspect the SQL and bindings](#compiling-and-binding) or [write your own SQL](#raw-sql-something-too-complex-to-be-generated)
* [Declare columns](#declared-columns), [join tables](#select-with-joins) or [count things](#aggregates)
* [Commit a transaction or make it roll back](#transactions)
* [Check your database dialect](#dialect-selection) and [tested versions](#tests)
* [Migrate older code](#migrating-older-code)

## Usage

Link to `QSqlBuilder::QSqlBuilder` and include `<QSqlBuilder/QSqlBuilder.h>` or
an individual header such as `<QSqlBuilder/Query.h>`. The examples below use
`using namespace QSqlBuilder;`, which also brings `OP` into scope. See the
[migration guide](docs/migration.md) for before-and-after examples.

Keep `Query` local to the thread that opened the connection. A `Query` can be
reused for multiple statements. The builders it returns are move-only and
their fluent calls take rvalues. The snippets assume an open `QSqlDatabase db`,
the tables shown and, where needed, the `Users` and `Roles` structs from
[Declared columns](#declared-columns). Include `<QDebug>` for the output.

Some examples go straight to `.execute().rows` to save a few lines. In your
own code, check the result first. Did nobody match your WHERE clause, or
did you misspell the table name? An empty list won't tell you.

### Try it with SQLite

No server handy? The [little program in test/consumer](test/consumer/main.cpp)
creates its own `:memory:` database. Run it from the repository root with Qt
and the QSQLITE plugin available (set `CMAKE_PREFIX_PATH` if needed).

```sh
cmake -S test/consumer -B build/consumer -DCMAKE_BUILD_TYPE=Release
cmake --build build/consumer --config Release
(cd build/consumer && ctest -C Release --output-on-failure)
```

It inserts Ada and Bob and makes Ada Bob's mentor in one transaction.
Now, who is teaching whom? It's the same table twice, so give it two aliases.

```cpp
Query query(db);
const TableRef users("users");
const auto u = users.as("u");
const auto m = users.as("m");
const auto selected = query.select(u, {u["name"], m["name"].as("mentor")})
    .join(m, u["mentor_id"] == m["id"])
    .where(OP::EQ(u["id"], 2))
    .execute();
if (!selected)
    qWarning() << selected.error.text();
else
    for (const auto& row : selected.rows)
        qDebug() << row.value("name") << row.value("mentor");
```

The program checks for Bob and Ada, deletes Bob, then uses
`executeSql(sql, bindings)` to check that only Ada is left. It needs no
`RETURNING`, so it runs with the SQLite shipped with Qt 5.15.2 too.

### Connections and lifetime

Hand `Query` a connection you own: it is borrowed and never opened, closed or removed by the library.

```cpp
{
    QSqlDatabase db = QSqlDatabase::addDatabase("QPSQL", "my_connection");
    db.setHostName("127.0.0.1");
    db.setDatabaseName("db_name");
    db.setUserName("root");
    if (!db.open()) {
        qWarning() << db.lastError().text();
    } else {
        Query query(db);                             // db is borrowed, not taken over
        auto selected = query.select("my_table", {"id", "name"}).execute();
        if (selected)
            for (const auto& row : selected.rows)
                qDebug() << row.value("name");
        else
            qWarning() << selected.error.text();

        Query another(db); // same connection, same transaction
        QSqlQuery raw = another.executeSql("SELECT 1");
    }
} // db, the builders and any open cursors are gone before removeDatabase()
QSqlDatabase::removeDatabase("my_connection");   // the owner disposes of the connection itself
```

- The connection must be valid, open and belong to the calling thread when `Query` is constructed, otherwise `std::invalid_argument` or `std::runtime_error` is thrown.
- If the connection is closed or removed, execution fails with a connection error. The library never switches to the default connection or reconnects automatically.
- Builders keep a shared reference to the `Query`'s execution context, not to the `Query` object, so a builder stored from a temporary `Query` stays valid:

```cpp
auto pending = Query(db).select("my_table", {"id"}).where(OP::GT("id", 10));
auto result = std::move(pending).execute(); // fine, the temporary Query is long gone
if (!result)
    qWarning() << result.error.text();
```

The result keeps its own error. A named `Query` also gives you `lastError()` and
`hasError()` for the latest operation through that context. Check them before
running another statement, especially when using `executeSql()`.

- `Query` is move-only. A moved-from `Query` may only be destroyed or assigned to; any other call throws `std::logic_error`.
- Use the connection and its builders in the thread that opened it. An operation attempted from another thread reports a connection error.
- To migrate from `Config`, open the connection in the application and pass it to each `Query` as shown above. Queries on the same connection participate in the same transaction. Finish using raw `QSqlQuery` cursors before closing the connection.

### Logging

SQL logging is disabled by default. The library has two categories:

- `qsqlbuilder.sql`, debug level: the SQL template of every statement sent, the raw SQL of
  `executeSql()` included, without the quotes `qDebug()` would put around it. Bound values
  are never logged. Any literal you put directly in the SQL text will be visible.
- `qsqlbuilder.transaction`, warning level and on by default: a ROLLBACK that failed after
  an exception in `transact()`, which has no result of its own to report it.

Turn the SQL log on with a rule, in code:

```cpp
#include <QLoggingCategory>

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
`qsqlbuilder.*.debug=false` turns off debug output for both categories.

### CRUD with an explicit table

Pass the table to each operation on a `Query(db)`.

```cpp
using namespace QSqlBuilder;

Query query(db);
auto users = query.select("users", {"id", "name"})
    .where(OP::EQ("active", true))
    .orderBy("name", Order::ASC)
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
Query query(db);
const auto u = TableRef::qualified({"sales", "users"}).as("u");
const auto r = TableRef::qualified({"sales", "roles"}).as("r");
auto users = query.selectAll(u).join(r, u["role_id"] == r["id"]).execute();
```

### Migrating older code

If you used to write `Query query(db, "users")`, keep `Query query(db)` and
pass `"users"` to each operation. `selectAll("users")` asks for every column.
The builder no longer looks up your columns or primary key.

Replace `perform()` with `execute()` and check the result before using its
`rows` or `rowsAffected`. For a generated key, ask for it with
`returning({"id"})`. The [migration guide](docs/migration.md) also covers
transactions, raw SQL, grouping and sorting.

If your code names builder types explicitly, `InserterPerformer` is now
`RowInserter` and `TypedInserterPerformer` is `TypedRowInserter`. Use
`Join` and `Order` in place of `Join::JoinType` and `Order::OrderType`.
You can keep writing `Join::LEFT` and `Order::DESC`.

### Compiling and binding

`build()` returns a `QSqlBuilder::CompilationResult`, containing either a
`CompiledQuery` with `sql()` and ordered `bindings()`, or a `CompileError`
with a message. The same compiler supplies the statement that `execute()`
prepares and executes, and each statement returns its own result: a
`SelectResult` with `status`, `error` and `rows` from a SELECT, an
`InsertResult` with the `rows` of an explicit `returning()` from an INSERT, and
an `ExecutionResult` with the affected-row count from an UPDATE or a DELETE.
For writes, zero affected rows can be a success. A count of `-1` means the
driver didn't report one. Check the result itself for success.

Construct a builder directly to inspect its SQL before registering a database:

```cpp
#include <QSqlBuilder/Selector.h>

using namespace QSqlBuilder;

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
  result selects no row. Use `OP::IS_NULL` or `OP::IS_NOT_NULL` to match NULL or
  non-NULL rows. Empty IN compiles to `1 = 0` and empty NOT IN to
  `NOT (1 = 0)`, true for every row. Repeated `where()` calls replace the
  predicate and its bindings.
- A named predicate can be given to any number of builders: `where()`, `having()`
  and `join()` take a clause by value and copy a named one. `std::move` hands the
  clause over and leaves it empty. An empty clause is refused at build time
  wherever it is used, alone or inside a compound condition, so no statement runs
  without its predicate; it is usable again once assigned to.
- `orderBy()` and `groupBy()` accept names, column references and trusted
  `RawSql` expressions. You can also sort by an aggregate.
  `having()` takes a clause. For a trusted SQL predicate, use
  `OP::Clause::trustedSql()`. Keep both kinds of SQL fragment free of bind
  markers. To bind values in your own statement, see [Raw SQL](#raw-sql-something-too-complex-to-be-generated).
- Use `OP::Clause::build()` to inspect a predicate and its bindings.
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
| SELECT pagination | `LIMIT` / `OFFSET` | `LIMIT` / `OFFSET`, with `LIMIT -1` for offset alone | `OFFSET` / `FETCH NEXT`, or `TOP (0)` for a zero limit (2012 or later) |
| RIGHT JOIN | Yes | Since 3.39 | Yes |

The SQLite runtime version is queried on the first connected build that
requests returned columns or a RIGHT JOIN, then cached in the query context.
SQLite predicate column names and returned column names use backticks so
that an unknown identifier raises an error. SQL Server uses bracket quoting
for structured identifiers.

Omit `limit()` to return all matching rows from the requested offset.
`limit(0)` succeeds with an empty result for a valid query, including with
an offset. The last `limit()` call wins and a negative limit fails compilation.
SQL Server requires `orderBy()` for any page, including a zero-sized page,
and rejects negative offsets. Blank sort terms fail compilation on every dialect.

SQL Server also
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

Here `main` is the SQLite database name. `sameRole` compares two columns
and can go straight into `join(r, sameRole)`. In `hasName` the very same
spelling, `r.id`, is just text someone might have typed into a search box.

```cpp
using namespace QSqlBuilder;

const auto u = TableRef::qualified({"main", "users"}).as("u");
const auto r = TableRef("roles").as("r");
const auto sameRole = u["role_id"] == r["id"];        // two identifiers
const auto hasName = u["name"] == QStringLiteral("r.id");  // one bound value

auto built = Selector(u, {u["id"].as("user_id"), u["name"]}).where(hasName).build();
auto result = Query(db).select(u, {u["id"].as("user_id"), u["name"]}).where(hasName).execute();
if (!result)
    qWarning() << result.error.text();
```

`TableRef(name)`, `ColumnRef(name)`, `table[name]` and `.as(alias)` take
one literal identifier component each, including spaces, dots or double quotes.
Use `qualified({...})` to supply multiple components. The renderer quotes each
component for the dialect, escapes embedded delimiters and rejects missing,
blank or NUL-containing components at build time. An aliased table qualifies
its columns with the alias. A single-source SELECT also qualifies bare
projection columns, and the names given to `orderBy()` and `groupBy()`, with
the table or its alias. References
and predicates own their inputs and can be reused after the original table
objects are destroyed.

A string that names a table or a column is one identifier, in the shorthand
(`select("users", {"id", "name"})`, `insert(table, fields)`, `orderBy("name", Order::ASC)`,
`groupBy("name")`) as in `ColumnRef(name)`: `users.id` is a column called that,
and a qualification is `users["id"]` or `ColumnRef::qualified({"users", "id"})`.
Use `selectAll(table)` for all columns of the base table. A `RawSql("*")`
projection includes the joined tables too. The names are quoted and
preserve case, so use the stored spelling on databases that fold unquoted
names. The `OP` helpers take a structured column, or a plain name or a dotted
path of identifiers, `OP::EQ("u.id", 42)` being `"u"."id" = ?`; a column whose
name contains a literal dot goes in as `OP::IS_NULL(ColumnRef("a.b"))`.

Use the [aggregates](#aggregates) for common functions like `COUNT()` and
`RawSql` for other trusted expressions (see [Extras](#extras)). For an alias on
a column, use `u["name"].as("display_name")`. The driver supplies the keys in
each result `QVariantMap` and may normalize quoted names. Duplicate keys fail
at build time when the names are known and at execution when the driver
reports duplicates, for example with `*` or a raw expression. Give the
projected columns distinct aliases to keep both values.

### Declared columns

When a table comes up in more than one place, declare it once as a plain
struct and stop retyping the names:

```cpp
#include <QSqlBuilder/QSqlBuilder.h>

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
`u.table["id"]`. `update(u)`, `deleteFrom(u)` and `insert(u, u.name, …)` go through the same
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
`execute()` are. Nothing can be built or run before that first row.

```cpp
using namespace QSqlBuilder;

Query query(db);
auto result = query.insert("users", {"name", "role_id"})
    .values({"Alice", 42}).values({"Bob", 17}).returning({"id"}).execute();

const TableRef table("users");
auto other = query.insert(table, {table["name"], table["role_id"]})
    .values({"Eve", 19}).returning({table["id"]}).execute();
```

`insert(u, u.name, u.active)` is typed when `name` and `active` are declared
`Column<T>` members. It checks row arity and types at compile time, and
`sqlNull` takes its type from the column. `insert(u, {u.name, u.active})`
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

- The first `values()` turns a `TypedInserter` into a `TypedRowInserter`.
  You can then add rows, call `returning()`, inspect the SQL with `build()`
  or run it with `execute()`. The [same dialect rules](#insert) apply to
  both forms.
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
QSqlQuery q = query.executeSql("SELECT id, name FROM my_table ORDER BY id");
```

Keep the `Query` alive while you use the cursor. For a query with values, pass
one `QVariant` per `?`, in order. Say you have a timestamp `since` and an integer
`cameraId` and you'd rather write the following yourself.

```cpp
const auto query = Query(db);
QSqlQuery recent = query.executeSql(
    "WITH recent AS (SELECT * FROM events WHERE created_at > ?) "
    "SELECT * FROM recent WHERE camera_id = ?",
    {since, cameraId});
if (query.hasError())
    qWarning() << query.lastError().text();
else
    while (recent.next())
        qDebug() << recent.value("camera_id");
```

The same connection and transaction rules apply. A failed `prepare()` or
`exec()` shows up in `lastError()` and causes `transact()` to roll back.
Supply one trusted statement with positional placeholders. Bind a NULL with
the type of its column (see [SQL Server through QODBC](#sql-server-through-qodbc)).
For something *really* complex you can always use a plain `QSqlQuery`.
You've already got the connection, after all.

### Select

```cpp
auto res = Query(db)
                .select("my_table", {"id", "name"})
                .where(OP::EQ("some_field", "some_value") && OP::LE("id", 1234))
                .orderBy("id", Order::DESC)
                .limit(3)
                .offset(20)
                .execute();
if (!res)
    qWarning() << res.error.text();

auto matches = Query(db)
        .select("my_table", {"id", "name", "guid"})
        .where(OP::IN("id", {23, 55, 66, 77}) || OP::IS_NOT_NULL("some_key"))
        .orderBy("id", Order::ASC)
        .execute();
if (matches)                                     // succeeded(): a failed SELECT has an error instead
    for (const auto& row : matches.rows)
        qDebug() << row.value("name");
else
    qWarning() << matches.error.text();
```
The result is a `QSqlBuilder::SelectResult` with `status`, `error` and `rows`, a `QList<QVariantMap>` keyed by column name or projection alias. A SELECT that ran and matched nothing succeeds with an empty `rows`, so check the result before testing `rows.isEmpty()`; `LIMIT 1` too gives a collection of at most one row, never a scalar. Keys come from the driver. QSQLITE can strip double quotes from a column name in the result metadata. Use an explicit alias such as `table["quoted\"name"].as("quoted_name")` for a stable key in that case.

Yes, the WHERE part generates quite a few parentheses. That's how your C++
logic gets translated into SQL without surprising permutations. Combine
conditions with `&&`, `||` and `!` in one `where()`. Calling `where()` again
replaces the previous condition.

### Delete

```cpp
const auto query = Query(db); // yeah, you can have a variable
const auto result = query.deleteFrom("my_table").where(OP::EQ("id", 11)).execute();
if (!result)
    qWarning() << result.error.text();
else if (result.rowsAffected == 0)
    qInfo() << "no such row";            // executed fine, nothing matched
else if (result.rowsAffected < 0)
    qInfo() << "deleted, count unknown"; // executed fine, the driver reports no count
else
    qInfo() << result.rowsAffected << "row(s) deleted";
```

Pretty simple. A successful DELETE can affect zero rows. The driver may also
report `-1` when it doesn't know the count.

Forgot the `where()`? The builder refuses to run the DELETE. If you really
want to empty the table, say so with
`query.deleteFrom("my_table").allRows().execute()`. The same rule applies
to a declared table. Do check the condition itself, though. An empty
`NOT IN` list matches every row.

### Update

```cpp
Query query(db);
const auto updated = query
    .update("my_table").set("descr", "OLOLOLO")
    .where(OP::LE("id", 100500))
    .execute();
if (!updated)
    qWarning() << updated.error.text();
else
    qInfo() << "Rows affected:" << updated.rowsAffected;
```

UPDATE returns the same `ExecutionResult` as DELETE. It needs at least one
`set()` and either a `where()` or an explicit `allRows()`. For example,
`query.update("my_table").set("descr", "OLOLOLO").allRows().execute()`
updates every row. Each `set()` takes a name or a column reference. Its
value is bound in call order, before the WHERE values (see
[Typed UPDATE and DELETE](#typed-update-and-delete)).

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

Here's an example adapted from the project's self-test. To play with it,
use a fresh SQLite connection (SQLite 3.35+ for `RETURNING`). We'll use a
temporary table so you can break things to your heart's content.

```cpp
#include <QUuid>
#include <stdexcept>

Query query(db);
const QString TARGET_TABLE = QStringLiteral("transaction_demo");
if (!query.executeSql("CREATE TEMP TABLE transaction_demo ("
                      "_id INTEGER PRIMARY KEY, _otype INTEGER, guid TEXT UNIQUE, name TEXT)").isActive())
    throw std::runtime_error(query.lastError().text().toStdString());

const auto GOOD_NAME = QUuid::createUuid().toString();
const auto committed = query.transact([&query, &TARGET_TABLE, &GOOD_NAME] {
    const auto inserted = query
            .insert(TARGET_TABLE, {"_otype", "guid", "name"})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .returning({"_id"})
            .execute();

    if (!inserted)
        return; // transact() has already recorded the failure
    if (inserted.rows.size() != 2)
        throw std::runtime_error("Expected two inserted rows");

    const auto id = inserted.rows.first().value("_id");
    query.deleteFrom(TARGET_TABLE).where(OP::EQ("_id", id)).execute();
});
if (!committed)
    throw std::runtime_error(committed.error.text().toStdString());

// The transaction has committed. Let's check there's only one of our two records left.
const auto check1 = query.selectAll(TARGET_TABLE).where(OP::EQ("name", GOOD_NAME)).execute();
Q_ASSERT(check1);
Q_ASSERT(check1.rows.count() == 1);
```

Want to see it roll back? Let's try breaking the same transaction in two different ways.
Continue with the same `query` and `TARGET_TABLE`. `_id` is the primary key. We'll insert two
rows and then try to give them both the same ID.

`transact()` returns a `TransactionResult`, so we can also see what went wrong.

```cpp
const auto marker = QUuid::createUuid().toString();
const auto result = query.transact([&query, &TARGET_TABLE, &marker] {
    const auto inserted = query.insert(TARGET_TABLE, {"_otype", "guid", "name"})
        .values({33, QUuid::createUuid().toString(), marker})
        .values({33, QUuid::createUuid().toString(), marker})
        .returning({"_id"})
        .execute();

    if (!inserted)
        return;
    if (inserted.rows.size() != 2)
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
query.update(TARGET_TABLE).where(OP::EQ("_id", last)).execute();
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
with table references such as `r["name"]`. Give projections distinct output
names with `.as()` when they share a column name.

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
// Using u and r from the first JOIN example
auto s = Query(db).select(u, {u["id"], u["name"]});
s = std::move(s).join(r, u["role_id"] == r["id"]);
auto result = std::move(s).execute();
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

SQLite can read an unknown name in double quotes as a string literal. Imagine
grouping everything by the word "idd" because of a typo! For this reason the
builder uses backticks for bare SQLite references in joined projections,
aggregate arguments, `groupBy()` and `orderBy()`. SQLite then reports the typo.

### Grouping, ordering and DISTINCT

`orderBy()` and `groupBy()` take a column reference, a declared column included,
quoted and qualified like a projection:

```cpp
const Users u("u");
auto grouped = Query(db).select(u, {u.roleId, u.active, COUNT().as("total")})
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

What if you'd like to count names ignoring case? Pass the expression as
`RawSql` and use the same expression for the projection, grouping and sorting.
An ordinary string like `"LOWER(name)"` would name a column literally called
`LOWER(name)`.

```cpp
const TableRef users("users");
const RawSql folded("LOWER(name)");
auto duplicates = Query(db).select(users, {folded.as("name_key"), COUNT().as("total")})
    .groupBy(folded)
    .having(COUNT() > 1)
    .orderBy(folded, Order::ASC)
    .execute();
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
is up to the database. Give an aggregate an alias for a predictable result key.
A project with `MIN(a, b)` and `MAX(a, b)` macros of its own, or from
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
without `OUTPUT`, and binary data. A `QByteArray` with NUL bytes reaches
`varbinary(max)` as a bound binary parameter and comes back byte for byte. So
do typed NULLs, Unicode and long text, `QDateTime` with milliseconds, `bool`,
`int` and 64-bit integers.

Limits of the engine and the driver, reported rather than worked around:

- **NULL needs a type.** QODBC binds an untyped `QVariant()` as a `varbinary`
  NULL and a typed NULL with its own kind. SQL Server refuses the first for
  `date`, `time` and `datetime2` columns and the second for a column of another
  kind. On Qt 6 use `QVariant(QMetaType::fromType<QString>())` for text or
  `QVariant(QMetaType::fromType<QByteArray>())` for binary data. On Qt 5.15
  use `QVariant(QVariant::String)` or `QVariant(QVariant::ByteArray)`.
  For a declared column, `sqlNull` works on both.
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
- **The deprecated driver.** The `SQL Server` driver shipped with Windows carries
  strings, blobs, numbers and `datetime2` parameters. It cannot bind `QDate`
  or `QTime` and returns
  `date`, `time` and `datetime2` columns as text. Microsoft ODBC Driver 17 or
  18 is the supported one.

### Extras

```cpp
using namespace QSqlBuilder;
const auto query = Query(db);

const TableRef table(QStringLiteral("my_table"));

auto res = query.selectAll(table)   // SELECT "my_table".* FROM "my_table"
            .orderBy("_id", Order::ASC)
            .limit(5)
            .execute().rows;

auto stats = query.select(table, {COUNT().as("count"), MAX(table["_id"]).as("max_id")})
    .execute();
if (stats && !stats.rows.isEmpty())
    qDebug() << stats.rows.first().value("count") << stats.rows.first().value("max_id");
```

There are probably some other hacky ways to use the builder. For an expression
of your own, try `RawSql("LOWER(name)").as("lower_name")`. Keep user input
in the bound values. The builder takes you at your word when you give it SQL.

## Building

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.7.3/gcc_64
cmake --build build
(cd build && ctest --output-on-failure)
```

The build exposes the namespaced `QSqlBuilder::QSqlBuilder` target (static library). Configuration options:

- `QSQLBUILDER_BUILD_TESTS` (default `ON` for a top-level build, `OFF` when the library is embedded as a subproject or through FetchContent) — build the unit, prepared, regression and macro tests.
- `QSQLBUILDER_BUILD_INTEGRATION_TESTS` (default `OFF`) — additionally build the opt-in integration test target.
- `QSQLBUILDER_QT_MAJOR` — build against that Qt major (`5` or `6`). When unset, the library reuses the Qt major the parent project already found, and discovers Qt 6 first when nothing chose yet.

## Using it from your own project

An application with an existing Qt 5.15 or Qt 6 SDK needs no package manager. The library installs a relocatable CMake package and builds under FetchContent; both paths give the same `QSqlBuilder::QSqlBuilder` target, and Qt Core and Sql come along while the library's tests and the Qt Test dependency stay opt-in.

### An installed package

Install once, from a checkout or a release archive:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DQSQLBUILDER_BUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX=/path/to/prefix
cmake --build build --config Release --target install
```

Nothing in the install tree points back at the build machine, so move it wherever you like. Point `CMAKE_PREFIX_PATH` at the prefix — the directory holding `lib/cmake/QSqlBuilder` — or point `QSqlBuilder_DIR` straight at that `lib/cmake/QSqlBuilder` directory:

```cmake
find_package(QSqlBuilder 1.0 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE QSqlBuilder::QSqlBuilder)
```

### FetchContent

This example uses the 1.0.0 release tag. To try a particular revision,
replace `v1.0.0` with its full commit SHA.

```cmake
include(FetchContent)
FetchContent_Declare(qsqlbuilder
    GIT_REPOSITORY https://github.com/MasterAler/qsqlbuilder.git
    GIT_TAG v1.0.0)
FetchContent_MakeAvailable(qsqlbuilder)
target_link_libraries(my_app PRIVATE QSqlBuilder::QSqlBuilder)
```

The [test/consumer](test/consumer) program is the minimal example of both paths (`-DQSQLBUILDER_CONSUMER_MODE=installed` and `...=fetch`; the fetch mode takes a source archive and its SHA256), and the CI `package` job runs it against a relocated install and against a `git archive` of the checked-out revision.

See [Conan 2](docs/conan.md) for using QSqlBuilder with an existing Qt SDK or a Qt package from Conan, and the [vcpkg overlay](docs/vcpkg.md) for the library with Qt 6 from vcpkg.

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

The `unit`, `prepared`, `regression` and `macros` tests run without an external server. The database tests use disposable SQLite databases. Tests that need successful `INSERT ... RETURNING` skip on SQLite versions before 3.35. The insert result regression also checks refusal before a write on older SQLite.

The `regression` suite checks the SQL and the order and types of the bound
values. It also reads the data back, including Unicode, quotes, whitespace,
blobs with embedded NULs, typed NULLs, dates, times and 64-bit integers.
The SQL Server cases additionally check T-SQL, pagination and transactions.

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

1. Build it with `-DQSQLBUILDER_BUILD_INTEGRATION_TESTS=ON`.
2. Point it at a **dedicated, empty disposable database whose name starts with `qsqlbuilder`** via environment variables.

```
QSQLBUILDER_TEST_PGHOST, QSQLBUILDER_TEST_PGDB, QSQLBUILDER_TEST_PGUSER   (required)
QSQLBUILDER_TEST_PGPASSWORD, QSQLBUILDER_TEST_PGPORT                      (optional)
```

The suite skips if required settings are missing. It checks that both connections reach the same database, refuses existing test tables and drops its own tables during cleanup.

## Credits

Extra thanks to Igor Oferkin for the convenient idea of WHERE clauses.

**GL;HF**
