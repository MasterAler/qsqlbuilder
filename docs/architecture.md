# Architecture and API direction

This is a forward-looking design note, not documentation of implemented features. Examples below show intended ergonomics; names, overloads, and compatibility decisions require implementation and review.

## 1. Existing strengths and known issues

Keep the fluent builder, small CRUD classes, Qt types, move-only builder stages where useful, and boolean predicate composition with OP::EQ/IN, &&, || and !. Avoid ORM models, reflection, tracking/persistence state and schema migration frameworks.

The current core borrows or owns its connection (#4), prepares statements
with typed bindings (#5), uses that path for CRUD (#6) and decides
transactions on the first failed operation on the connection (#7). The
remaining legacy behaviors include JOIN pairs anchored to the base table,
and INSERT results using RETURNING and integer IDs.

## 2. Compilation and execution

A minimal conceptual interface:

```cpp
struct CompiledQuery {
    QString sql;
    QVariantList bindings;
};
```

In #5, internal fragments compose SQL and ordered bindings without a connection. After resolving operand roles, the caller appends trusted SQL syntax and explicit value fragments in SQL order, for example UPDATE SET before WHERE. A value fragment emits one positional marker and retains the original QVariant, including typed SQL NULL. Compilation rejects an empty statement. The driver validates SQL syntax and schema. Dialect choices are explicit inputs to the caller's rendering code.

Trusted syntax fragments are for parameter-free SQL supplied by the renderer. Arbitrary raw statements, caller-managed placeholders and syntax the driver might interpret as a marker (such as a PostgreSQL `?` operator) use `performSQL()` or a caller-managed `QSqlQuery`, as appropriate.

#6 exposes `QSqlBuilder::CompilationResult` from `build()`: a
`CompiledQuery` with SQL and bindings or a `CompileError`. Standalone
builders take the table and explicit statement inputs. Connected builders
resolve the legacy implicit projection, returning key and JOIN qualification
on demand, then call the same renderer. JOIN qualification looks up exact
column operands while rendering, including inside nested predicates.

Connection lifetime (decided in #4): a Query and the generators created from it share a reference-counted execution context (connection handle and last error). The context is the single place that talks to the driver, and its `performSQL()` rejects an invalid, closed or foreign-thread connection before touching the driver, returning a query detached from every connection: a default-constructed QSqlQuery attaches itself to the application's default connection, and `exec()` on a closed one fails without setting `lastError()`. Checks run validity, driver thread, open state, in that order: driver methods are virtual and are only called on a driver living in the calling thread. The prepared execution path belongs in that same context.

Prepared execution checks the compilation result and connection before calling `prepare()`, `addBindValue()` and `exec()`. Each operation returns its own status (compile, connection, prepare, execution or success) and preserves the original driver error on failure. An error reported while fetching rows also counts as an execution failure. The result holds column names and rows in column order for SELECT, or the driver's affected-row count for other statements. A successful result can have zero rows. The result and its error can be used after the originating Query and its context are gone because the adapter consumes and destroys the cursor while the connection is alive. The raw `performSQL()` cursor retains its existing connection lifetime contract. Optional prepared SQL logging prints only the SQL template.

Transactions (#7): `Query::withTransaction()` runs a callback between BEGIN and
COMMIT or ROLLBACK on the connection of the Query it was called on, and returns a
`TransactionResult` with the status (Committed, RolledBack, BeginFailed,
CommitFailed, RollbackFailed), the first failure and a failed ROLLBACK. While the
callback runs, a transaction scope registered for the connection in its thread
receives the error of every operation that fails there through the library,
whichever `QueryContext` ran it, including builders retained from temporaries,
failures before the driver is reached and driver calls that fail without an
error; the first one decides the outcome, and a stale `lastError()` does not.
After a failure nothing more is dispatched on that connection: each further
operation fails with a transaction error naming the cause, because an engine may
end the transaction by itself and a later statement would persist outside it.
The context that started the transaction is kept alive across the callback.
Nested calls on the connection are refused, an exception from the callback is
rethrown after the rollback. The registry is thread-local and keyed by
connection name: nothing is shared between connections or threads. Limits: a
caller-driven `QSqlQuery`, a transaction begun outside the library and
operations attempted from another thread (which fail with a connection error)
are not tracked; the legacy `bool transact()` is kept as a wrapper that reports
only whether the transaction committed.

Write safety (#7): an UPDATE without `where()` fails compilation unless
`allRows()` allows it; DELETE always requires an explicit clause. UPDATE and
DELETE return the affected-row count or the error from `execute()`; `perform()`
keeps its "affected rows > 0" meaning. #12 defines generated-key policy.

## 3. Identifiers, values and trusted expressions

Identifiers cannot be bound as SQL parameters. Model references structurally; qualify and quote each component using database-appropriate rules. Legacy plain names and qualified strings can be supported with a documented parser/validation strategy. Distinguish:
- identifier reference (a column/table/alias, not arbitrary SQL),
- bound value,
- explicit trusted SQL expression (e.g. dialect-specific expression or function).

The small expression representation should retain enough structure for composition and alias resolution. A general SQL AST/parser is not a goal, but final SQL strings must not be rewritten with replace(). Preserve OP syntax, and evaluate additional operator overloads carefully (column-to-column is not column-to-string). Typical query example (proposed):

```cpp
using namespace QSqlBuilder;

const auto u = TableRef("users").as("u");
const auto r = TableRef("roles").as("r");
auto rows = Query(db)
    .select(u, {u["id"], u["name"], r["title"]})
    .join(r, u["role_id"] == r["id"])
    .where((u["active"] == true) && OP::IS_NULL(u["deleted_at"]))
    .perform();
```

In #8, `TableRef`, `ColumnRef` and `Projection` own their names, qualifiers
and aliases. `OP::Clause` owns its expression tree and keeps columns, bound
QVariants and `RawSql` distinct. Predicate and projection rendering share the
same reference renderer. It uses ANSI double quoting without a connection.
The explicit-source overload is `Query(db).select(table, projections)`, and
the standalone equivalent is `Selector(table, projections)`. SELECT rejects
duplicate result keys at compile time for known names and before mapping rows
for driver-supplied names.

#9 extends JOIN to accept arbitrary ON predicates, including references to
previously joined tables, and CROSS without ON. The pair-based legacy JOIN
already uses the same predicate renderer. See the README for migration of
legacy projections to explicit identifiers or trusted expressions.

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
// Conceptual typed table wrapper around TableRef and ColumnRef.
struct Users {
    TableRef table;
    ColumnRef id;
    ColumnRef name;
    ColumnRef roleId;

    explicit Users(QString alias)
        : table(TableRef("users").as(alias)),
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

Use C++17 and CMake with Qt 5.15 or Qt 6. Expose one namespaced target through the installed package and FetchContent (#17). Propagate the matching Qt Core and Sql dependencies without requiring Qt Test in consuming applications.

Use the same consumer example to verify Conan 2 (#22) and the vcpkg overlay (#23). For external Qt, require an explicit SDK selection and prevent binary reuse across incompatible Qt builds. Keep SDK paths local to the build environment. Test package-manager-provided Qt independently.

Relevant Qt documentation: [QSqlQuery](https://doc.qt.io/qt-6/qsqlquery.html), [QSqlDatabase](https://doc.qt.io/qt-6/qsqldatabase.html), [QSqlDriver](https://doc.qt.io/qt-6/qsqldriver.html).
