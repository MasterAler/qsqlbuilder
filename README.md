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
                .where(OP::EQ("some_field", "some_value") && OP::LE("id", 1234)) // WHERE ("some_field" = 'some_value') AND ("id" <= 1234)
                .orderBy("id", Order::DESC)
                .limit(3)
                .offset(20)
                .perform();

auto res = Query("my_table")
                .select({"id", "name", "guid"})
                .where(OP::IN("id", {23, 55, 66, 77}) || !OP::IS_NULL("some_key")) // WHERE ("id" IN ('23', '55', '66', '77')) OR NOT("some_key" IS NULL)
                .orderBy("id", Order::ASC)
                .perform();
``` 
You'll get a `QVariantList<QVariantMap>`, each map contains same column names as specified in `select()`, aliases ("col AS smth") are also supported. Actually, aliases should save you from trying to figure out, how the `join()` is working in details.

NOTE: the WHERE part is implemented cpp-style, it generates lots of braces, but that is how your natural cpp logic is being translated into SQL without surprising permutations. Order of the calls does not matter, except for joins. That WHERE clauses are used by all the generators internally.

### Delete

```cpp
const auto query = Query("my_table"); // yeah, you can have a variable
bool ok = query.delete_(OP::IN("id", {11, 22, 33}).perform();
```
Pretty simple, result means "affected rows > 0";
 
### Update

```cpp
bool ok = query
            .update({{"descr", "OLOLOLO"}})
            .where(OP::LE("id", 100500))
            .perform();
```
Same as DELETE, result means "affected rows > 0";

### Insert

```cpp
auto ids = query
            .insert({"some_number", "guid", "date"})
            .values({42, QUuid::createUuid().toString(), QDate::currentDate()})
            .values({42, QUuid::createUuid().toString(), QDate::currentDate().addDays(3)})
            .values({42, QUuid::createUuid().toString(), QDate::currentDate().addDays(-3)})
            .perform();
```
Returns a list of newly inserted ids. 
NOTE: this functional relies on "... RETURNINF id;" feature support, my target was PostgreSQL. The `Query` class will try to determine the primary key, but if you *really mean something strange* another column can be specified instead, like `Query("my_table", "some_col")`. It is just a string, you can pass there whatever `RETURNING` supports, but a have not tested that option thorougly.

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

You can even write a *nested* transaction, but the behaviour would much depend on the database engine. Once again, it would be similar to the one of QSqlDatabase.
On PostgreSQL, for example, you'll get a warning, but the code would not fail.

Note that the returned success/failure indicated transaction's success/failure. Qt's logic differs a bit, but I cannot imagine how would anyone handle the failure of rollback operation.

### Select with JOINs

```cpp
auto res = query
            .select({"id", "some_text", "name", "guid"})
            .join("other_table_name", {"some_fkey", "id"}, Join::INNER)
            .orderBy("id", Order::ASC)
            .perform();

auto res = query
            .select()
            .join("other_table_name", {"some_fkey", "id"}, Join::INNER, true) // overriding disambiguation resolution
            .orderBy("id", Order::DESC)
            .perform();
```

Well, that is where the tricky part is. While you are having only two joined tables everything is pretty simple -- you specify the parameters and still don't nave to care about methods' call order.
If you are not carefull and column's name disambiguation occurs, it's gonna be resolved in favour of the table, specified in the `Query`'s  constructor by deafult. Another behaviour can be obtained via boolean flag.

But things are different with multiple joins. Actually, `join()` is the only method that doesn't overwrite the state being called more than once, accumulating JOIN parts instead. I cannot imagine from the top of my head WHY would anyone write SQL with multiple JOINs and column disambiguation at the same time, so here works a simple rule -- if you do it's either resolved by default or you *may* set a magic flag again... but wherever you do it, resolution's gonna work only in favour of the table in the first `join()` call, whatever it be.

```cpp
auto res = complex_query
            .select({"_id", "some_text", "name", "guid", "some_date"})
            .join("second_table", {"some_fkey", "_id"}, Join::INNER, true)  // disambig can ONLY be resolved to this table, no matter where is the flag
            .join("third_table", {"date_fkey", "_id"}, Join::INNER, true)
            .where(OP::IN("_id", joinIds))
            .orderBy("_id", Order::ASC)
            .perform();
```
Honestly you should not write queries like that even manually.

### Extras 

```cpp
const auto query = Query("my_table");

auto res = query.select({"*"})   // this means "SELECT * FROM ..." 
            .orderBy("_id", Order::ASC)
            .limit(5)
            .perform();

res = query.select({"*"})   // this means "SELECT id, name, ... FROM ...", all column names are inserted  
            .orderBy("_id", Order::ASC)
            .limit(5)
            .perform();

res = query.select({"COUNT(*) as count"}).perform(); // yeah, you can use functions
Q_ASSERT(!res.isEmpty());
Q_ASSERT(res.first().toMap().contains("count"));

res = query.select({"MAX(_id) as max_id"}).perform(); // or even like that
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

Recorded baseline limitation, not hidden: Qt 5.15.2 bundles SQLite 3.33, while `INSERT ... RETURNING` requires SQLite >= 3.35. On such builds the insert-path unit tests are skipped with a message (they run fully on Qt 6). The binary-value rendering documented in issue #1 (hex text, not real binary binding) is pinned by tests as the current behavior.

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
