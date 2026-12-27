# QSqlBuilder roadmap

QSqlBuilder is for the queries you write over and over in a Qt application.
A table name and a few column names are enough to get started. If the same
names keep turning up, you can [declare the columns once](README.md#declared-columns)
and have the compiler check the values you pass.

## 1.0

The [public API](README.md#usage) covers CRUD, joins, grouping, basic
aggregates and transactions. The [migration guide](docs/migration.md)
covers the changes from the old API.

The release targets C++17 with Qt 5.15 or Qt 6. We test SQLite, PostgreSQL
and SQL Server through the drivers in the [test matrix](README.md#tests).
The [dialect table](README.md#dialect-selection) lists differences that
matter when you move a query between databases.

For the [1.0 release](https://github.com/MasterAler/qsqlbuilder/issues/17),
verify the versioned source archive with a clean build. Run the
[SQLite example](test/consumer) against a relocated CMake installation and
through FetchContent with Qt 5.15 and Qt 6. Check the PostgreSQL and SQL Server
integration results on the release revision too.

## What belongs in the builder?

* Keep ordinary queries short. Declaring a schema stays optional.
* Keep identifiers, bound values and trusted SQL expressions separate.
  `build()` lets you inspect the SQL and ordered bindings that `execute()` uses.
  See the [architecture notes](docs/architecture.md) for the details.
* Leave name resolution to the database. A query should be easy to build
  without a connection or a schema lookup.
* For a query that reads better as SQL, such as a CTE or a nested query,
  use [`Query::executeSql()` with bindings](README.md#raw-sql-something-too-complex-to-be-generated).
  A fluent equivalent for every SQL construct would defeat the point of a small builder.

## After 1.0

* Update the [vcpkg overlay](docs/vcpkg.md#the-source-pin) to the release
  commit and verify its archive checksum and SQLite consumer. The
  [Conan recipe](docs/conan.md) takes its version from CMake.
* Consider ConanCenter and the public vcpkg registry separately. Each
  submission needs maintainer approval. Neither is required to use the library.
* [Evaluate MySQL 8.4 through QMYSQL](https://github.com/MasterAler/qsqlbuilder/issues/35)
  for basic CRUD. Support depends on what works with the actual driver.

[Open issues](https://github.com/MasterAler/qsqlbuilder/issues) track the work.
[Contributions and suggestions](CONTRIBUTING.md) are welcome.
