# Architecture and API direction

This is a forward-looking design note, not documentation of implemented features. Examples below show intended ergonomics; names, overloads, and compatibility decisions require implementation and review.

## 1. Existing strengths and known issues

Keep the fluent builder, small CRUD classes, Qt types, move-only builder stages where useful, and boolean predicate composition with OP::EQ/IN, &&, || and !. Avoid ORM models, reflection, tracking/persistence state and schema migration frameworks.

The legacy implementation:
- generates SQL by manually escaping values; Where.cpp stringifies comparisons and trims string data. Binary insertion issue #1 illustrates the risk;
- connection lifetime is settled by #4: `Query(db, table)` borrows a caller-owned connection that the library never opens, closes or removes, the Config form owns one private connection per `Query`, and generators share a reference-counted execution context instead of holding a `Query` pointer;
- resolves JOIN column names with replacement in already-generated SQL, and treats each ON pair as attached to the base table;
- overwrites the last error during a transaction, and allows all-row mutations implicitly;
- assumes INSERT RETURNING and int IDs.

## 2. Compilation and execution

A minimal conceptual interface:

```cpp
struct CompiledQuery {
    QString sql;
    QVariantList bindings;
};
```

Builder state and expression composition produce a compiled query independent of connection I/O in the normal case. Execution is separate, operating on a caller-supplied QSqlDatabase with prepare(), addBindValue()/bindValue(), exec(), and error reporting. Driver/dialect selection and identifier rendering can be provided at compilation without mandatory schema introspection. Ordinary values retain original QVariant type; typed SQL NULL is explicit. Concatenate bindings in actual final SQL order, including ON before WHERE and UPDATE SET before WHERE; no global placeholder counter or guesswork about '?' in arbitrary raw SQL. Provide build() for inspection/testing and maintain a convenient perform() entry point.

Connection lifetime (decided in #4): a Query and the generators created from it share a reference-counted execution context (connection handle, table metadata, last error). The context is the single place that talks to the driver, and its `performSQL()` rejects an invalid, closed or foreign-thread connection before touching the driver, returning a query detached from every connection: a default-constructed QSqlQuery attaches itself to the application's default connection, and `exec()` on a closed one fails without setting `lastError()`. Checks run validity, driver thread, open state, in that order: driver methods are virtual and are only called on a driver living in the calling thread. The prepared execution path belongs in that same context; transactions keep their legacy `lastError()`-based logic until #7.

The error/result API should distinguish compile/prepare/exec failures, successful zero rows, returned rows and generated IDs. Do not log parameter contents by default. Transactions must surface failures across the entire transaction and clean up on exceptions. Require explicit all-row write intent. Nested transactions are an explicit policy, not an accidental driver behavior.

## 3. Identifiers, values and trusted expressions

Identifiers cannot be bound as SQL parameters. Model references structurally; qualify and quote each component using database-appropriate rules. Legacy plain names and qualified strings can be supported with a documented parser/validation strategy. Distinguish:
- identifier reference (a column/table/alias, not arbitrary SQL),
- bound value,
- explicit trusted SQL expression (e.g. dialect-specific expression or function).

The small expression representation should retain enough structure for composition and alias resolution. A general SQL AST/parser is not a goal, but final SQL strings must not be rewritten with replace(). Preserve OP syntax, and evaluate additional operator overloads carefully (column-to-column is not column-to-string). Typical query example (proposed):

```cpp
const auto u = Table("users").as("u");
const auto r = Table("roles").as("r");
auto rows = Query(db, u)
    .select({u["id"], u["name"], r["title"]})
    .join(r, u["role_id"] == r["id"])
    .where((u["active"] == true) && OP::IS_NULL("deleted_at"))
    .perform();
```

JOIN ON is an expression, not a pair of column names; a later join may refer to a previously joined source. Support aliases and self-joins, CROSS without ON, and clear projection aliases. A QVariantMap cannot represent duplicate output keys; define an explicit duplicate-key policy instead of silently losing data. The raw SQL escape hatch remains available for advanced queries, with caller responsibility for trusted syntax. Connection lifetime and result ownership must be independently reviewed.

## 4. Name resolution (open decision #10)

Native SQL name resolution is the default: an unqualified unique column is normally resolved by the database; an ambiguous one should fail rather than be silently guessed. The metadata-aware experiment can consider:
- Native: no schema lookup and preserve references as supplied;
- PreferBaseTable: opt-in policy for known ambiguity only; never choose the first joined table implicitly;
- Strict: opt-in validation when metadata is sufficient; explicit error or documented native fallback when it is not.

QSqlDatabase::record() can supply actual table columns, but it does not replace query-scope semantics (aliases, self-joins, expressions, subqueries, views, JOIN USING, case and quoting). Cache only if justified, local to an explicit connection/schema with invalidation after schema changes; handle missing metadata. Build ordinary queries without a DB round trip. This feature must never modify values or assembled SQL text.

## 5. Optional declared columns (open decision #11)

Declaration must remain optional. Compare three levels of ergonomics:
1. Dynamic, no declared schema: `u["name"]`.
2. Explicit declaration once, with named C++ members and optional value types, no macros. One possible prototype:

```cpp
// Conceptual only — TableRef and ColumnRef API is not yet implemented.
struct Users {
    TableRef table;
    ColumnRef id;
    ColumnRef name;
    ColumnRef roleId;

    explicit Users(QString alias)
        : table(Table("users").as(alias)),
          id(table["id"]),
          name(table["name"]),
          roleId(table["role_id"]) {}
};
```

Then use `Users u("u");`, `u.name` and `u.roleId` for repeated queries; each alias gets its own correctly scoped references. Column references must have safe ownership/value semantics, including after copy/move.

3. A compact optional declaration helper, possibly X-macro or Boost.Preprocessor, only if a small spike demonstrates a worthwhile reduction in boilerplate, sound error messages and no mandatory heavy dependencies. Compile-time descriptors can check names/members/types declared in C++ but cannot guarantee the live database schema matches. Consider C++17 techniques before introducing macro machinery. No ORM or migrations.

Both dynamic and declared references must compile via the same expressions/bindings pipeline. Do not freeze any public macro syntax until the design spike is reviewed.

## 6. Target SQL dialects

Prioritize PostgreSQL and SQLite during core refactoring. Microsoft SQL Server through QODBC is a required target for the supported release; account for OUTPUT INSERTED vs RETURNING, TOP/OFFSET FETCH, driver-appropriate identifiers, type/binary bindings and parameter limits. MySQL is not a release requirement.

Use small capability/dialect decisions for genuinely divergent syntax rather than duplicating a complete builder per backend. Optional RETURNING/OUTPUT is distinct from ordinary INSERT success; never assume int keys or infer all generated IDs from lastInsertId. Test real database drivers before asserting compatibility. SQL Server binary support (#1 / #13) requires actual QODBC integration evidence.

## 7. Testing and packaging

Pure builder tests compare SQL and bindings, including escaped/qualified identifiers, nested predicates, multi-row INSERT and binding order. Integration tests use disposable SQLite, dedicated PostgreSQL and SQL Server test instances. Track tested versions and feature matrix. Do not run original hard-coded test setup against existing user databases.

Modern CMake build with Qt 5.15/6 initial compatibility, C++17, namespaced target and install/export. Add a validated vcpkg overlay port before seeking upstream publication. Packaging is downstream of correctness, not a reason to compromise the DSL.

Relevant Qt documentation: [QSqlQuery](https://doc.qt.io/qt-6/qsqlquery.html), [QSqlDatabase](https://doc.qt.io/qt-6/qsqldatabase.html), [QSqlDriver](https://doc.qt.io/qt-6/qsqldriver.html).