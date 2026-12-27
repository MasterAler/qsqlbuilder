# Architecture and API direction

This is a forward-looking design note, not documentation of implemented features. Examples below show intended ergonomics; names, overloads, and compatibility decisions require implementation and review.

## 1. Existing strengths and known issues

Keep the fluent builder, small CRUD classes, Qt types, move-only builder stages where useful, and boolean predicate composition with OP::EQ/IN, &&, || and !. Avoid ORM models, reflection, tracking/persistence state and schema migration frameworks.

The current core borrows the caller's open connection (#4, #27), prepares statements
with typed bindings (#5), uses that path for CRUD (#6) and decides
transactions on the first failed operation on the connection (#7). JOINs take
table references and predicates, and the database resolves the names (#8–#10).
INSERT exposes an explicit returned-column list and a typed result (#12).

## 2. Compilation and execution

A minimal conceptual interface:

```cpp
struct CompiledQuery {
    QString sql;
    QVariantList bindings;
};
```

In #5, internal fragments compose SQL and ordered bindings without a connection. After resolving operand roles, the caller appends trusted SQL syntax and explicit value fragments in SQL order, for example UPDATE SET before WHERE. A value fragment emits one positional marker and retains the original QVariant, including typed SQL NULL. Compilation rejects an empty statement. The driver validates SQL syntax and schema. Dialect choices are explicit inputs to the caller's rendering code.

Trusted syntax fragments are for parameter-free SQL supplied by the renderer. Arbitrary raw statements and syntax the driver might interpret as a marker (such as a PostgreSQL `?` operator) use `executeSql()` or a caller-managed `QSqlQuery`, as appropriate.

Raw SQL with values (decided in #37, named `executeSql()` since #27): `Query::executeSql(sql, bindings)` takes the prepared path of the compiled statements for a statement the caller wrote. The SQL goes to `prepare()` as it is, positional placeholders included; each `QVariant` is bound in order with `addBindValue()`, and the live `QSqlQuery` comes back for iteration. Nothing is parsed, escaped or substituted, so the caller keeps to one statement and to `?` markers, and a NULL arrives typed as the caller made it.

#6 exposes `QSqlBuilder::CompilationResult` from `build()`: a
`CompiledQuery` with SQL and bindings or a `CompileError`. Standalone
builders take the table and explicit statement inputs. A connected builder names
its table like a standalone one and calls the same renderer; nothing is
looked up for it.

Connection lifetime (#4, updated in #27): a Query and the generators created from it share a reference-counted execution context (connection handle and last error). The context is the single place that talks to the driver, and its `executeSql()` rejects an invalid, closed or foreign-thread connection before touching the driver, returning a query detached from every connection: a default-constructed QSqlQuery attaches itself to the application's default connection, and `exec()` on a closed one fails without setting `lastError()`. Checks run validity, driver thread, open state, in that order: driver methods are virtual and are only called on a driver living in the calling thread. The prepared execution path belongs in that same context.

Prepared execution checks the compilation result and connection before calling `prepare()`, `addBindValue()` and `exec()`. Each operation returns its own status (compile, connection, prepare, execution or success) and preserves the original driver error on failure. An error reported while fetching rows also counts as an execution failure. The result holds column names and rows in column order for SELECT, or the driver's affected-row count for other statements. A successful result can have zero rows. The result and its error can be used after the originating Query and its context are gone because the adapter consumes and destroys the cursor while the connection is alive. The raw `executeSql()` cursors, bound values included, retain the existing connection lifetime contract, and a failed `prepare()` or `exec()` there is recorded and handed to a running transaction like any operation failure.

Logging (#27, stage 5) goes through two `QLoggingCategory`s in place of a global setter: `qsqlbuilder.sql`, debug level and off until a logging rule turns it on, prints the SQL template of each statement and no bound value; `qsqlbuilder.transaction` carries the warning of a ROLLBACK that failed after an exception, on by default like every warning.

Transactions (#7, one entry point since #27): `Query::transact()` runs a
callback, named or temporary and taken by value, between BEGIN and COMMIT or
ROLLBACK on the connection of the Query it was called on, and returns a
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
are not tracked. The result converts to `bool` explicitly, and `committed()`
says whether the transaction committed.

Write safety (#7): an UPDATE without `where()` fails compilation unless
`allRows()` allows it; DELETE always requires an explicit clause.

Results (#27, stage 3): `execute()` is the only way to run a statement, and
each statement returns its own result. SELECT gives a `SelectResult` with
`status`, `error` and `rows`, a `QList<QVariantMap>` keyed by result name: a
collection whatever the LIMIT, empty when nothing matched, and an error when
the statement failed, so the two are told apart. INSERT gives an
`InsertResult`: the driver's count and the rows an explicit `returning()`
asked for; no key is requested or discovered (`generatedId` and the automatic
integer key list are gone). UPDATE and DELETE give an `ExecutionResult` with
the affected-row count, zero included: zero is a write that ran and matched
nothing and is a success, -1 a count the driver does not report. A result
converts to no scalar and to no container, and is not iterated directly: the
rows are a member. `lastError()` and `hasError()` stay as diagnostics.

Typed writes (#33): `update(table)` and `deleteFrom(table)` take a `TableRef`, a
declared struct included by its conversion, and compile offline. `set(column,
value)` keeps assignments in call order and binds SET before WHERE. A
`Column<T>` applies the #11 value rules at compile time, then converts to `T`
for binding; `sqlNull` becomes a NULL `QVariant` of `T` on Qt 5 and Qt 6,
never an invalid `QVariant`, and NOT NULL stays with the database. A plain
`ColumnRef` keeps the dynamic `QVariant` path, never takes over a `Column<T>`
and takes no `sqlNull`. The build refuses, on every dialect, an aliased
target, an assignment from another reference (a column keeps the alias it was
made through, whatever the alias spells), a duplicate or empty SET and a
missing predicate without `allRows()`; DELETE takes `where()` or `allRows()`
the same way. A duplicate is by the dialect's comparison of identifier names:
ASCII case-insensitive on SQLite, exact elsewhere, with no guess about a server
collation. Identifiers are quoted component by component, assignment names
unqualified. The target and ownership checks are shared helpers for the INSERT
of #41.

Typed INSERT (#41): `insert(table, columns...)` returns `TypedInserter<Types...>`,
the columns' types being its template parameters, so every later `values()` is
checked against them: arity and value rules select one of three overloads
written once for both builder states, the refusals instantiating a tag that
names the problem, `Counts<columns, values>` or
`ValueMismatch<position, expected, actual>`. In both typed and dynamic INSERT,
the first `values()` call is required to reach the row stage that exposes
`build()` and `execute()`. The typed stages wrap `Inserter` and `RowInserter`
and append rows through `values(QVariantList)`. SQL compilation, dialects,
limits and execution stay non-template. Fields and returned columns are
references validated like the UPDATE's, and the string-list `insert()` is
untouched.

Explicit-table CRUD (#27, stage 2) uses the same references and dialect renderer
for structured inputs and shorthand names. Each shorthand name is one identifier
component. Dynamic INSERT accepts a column list and `QVariantList` rows, checks
arity when built, and shares the SQL renderer and explicit returned columns
with variadic typed INSERT. A braced list of declared columns becomes a list of
`ColumnRef` and therefore uses the dynamic value path. `selectAll(table)` renders
the base table's name or alias before `.*`, keeping schema qualification in FROM
and projecting only that source even when other tables are joined.

## 3. Identifiers, values and trusted expressions

Identifiers cannot be bound as SQL parameters. Model references structurally; qualify and quote each component using database-appropriate rules. Decided in #27: a plain string is one identifier, quoted whole and never taken for SQL, and a qualification is spelled with references. Distinguish:
- identifier reference (a column/table/alias, not arbitrary SQL),
- bound value,
- `sqlNull`, a NULL typed by the declared column it is assigned to (#33),
- explicit trusted SQL expression (e.g. dialect-specific expression or function).

The small expression representation retains structure for composition and alias resolution. Render each identifier and bound value from its operand. Typical query example:

```cpp
using namespace QSqlBuilder;

const auto u = TableRef("users").as("u");
const auto r = TableRef("roles").as("r");
auto rows = Query(db)
    .select(u, {u["id"], u["name"], r["title"]})
    .join(r, u["role_id"] == r["id"])
    .where((u["active"] == true) && OP::IS_NULL(u["deleted_at"]))
    .execute();
```

In #8, `TableRef`, `ColumnRef` and `Projection` own their names, qualifiers
and aliases. `OP::Clause` owns its expression tree and keeps columns, bound
QVariants and `RawSql` distinct. Predicate and projection rendering share the
same reference renderer. Offline compilation defaults to ANSI double quoting.
The explicit-source overload is `Query(db).select(table, projections)`, and
the standalone equivalent is `Selector(table, projections)`. SELECT rejects
duplicate result keys at compile time for known names and before mapping rows
for driver-supplied names.

#9 stores an optional `OP::Clause` with each join. The structured API renders
ON in call order, then WHERE and HAVING, using the same predicate renderer.
`crossJoin()` supplies a table without a predicate. The database resolves
references in ON, WHERE and HAVING: a bare name shared by two sources is its
error, never a guess. See the README for migration examples.

#46 keeps each ORDER BY and GROUP BY term and renders one clause of each
in call order, repeated calls accumulating where `where()` and `having()`
replace. Since #27 a term is a reference, a name or a trusted `RawSql`
expression: a reference, or a name as the reference of it, renders as a
projection does, qualified with the table or its alias when bare and
single-source, and binds nothing. A string is no longer SQL, and `having()`
takes a clause, `OP::Clause::trustedSql()` for a trusted one. A blank term is
refused, SQL Server pagination still needs a sort term, and `distinct()` is
idempotent.

The basic aggregates (#47) are one non-templated `Aggregate` value, made
by the factories `COUNT()`, `COUNT(column)`, `COUNT_DISTINCT`, `SUM`,
`AVG`, `MIN` and `MAX`: a projection, with the alias validation, or an
ORDER BY term, the column kept as a reference and rendered as SELECT
renders it. A predicate takes an aggregate as its subject against a
bound value, for `having()` alone: a clause knows whether it holds one
(`hasAggregate()`, trusted SQL not parsed), and the WHERE of a SELECT,
an UPDATE or a DELETE and an ON predicate refuse such a clause at build
time; GROUP BY takes no aggregate. Operand compatibility and result
types stay with the database.

## 4. Name resolution (decided in #10)

The [ADR on #10](https://github.com/MasterAler/qsqlbuilder/issues/10#issuecomment-7893747251)
records the decision: native resolution is the only mode. The builder
qualifies a reference only when there is nothing to guess:
`table["column"]`, a bare projection in a single-source SELECT, and a bare
name given to `orderBy()` or `groupBy()`. The column-pair `join()` overload,
its `QSqlDatabase::record()` lookups and the projections discovered from the
base table are gone; there is no PreferBaseTable, Strict, schema cache or
automatic disambiguation. The database reports ambiguous or unknown references.
SQLite can treat an unresolved double-quoted name as a string literal.
Single-source projections avoid that fallback through qualification.
Generated predicates and explicit INSERT result columns use SQLite's
backtick quoting to require identifier resolution, and so does a bare
reference next to a JOIN (the review of #27): a projection, an aggregate
argument, a GROUP BY or ORDER BY term, where a misspelled name would else
group, sort or count by a constant.

## 5. Declared columns (decided in #11)

Declaration is optional and lives in user code: a plain struct with a `TableRef`
and `Column<T>` members, one instance per table reference. `Column<T>`
(`<QSqlBuilder/Column.h>`) derives from `ColumnRef` and adds typed comparisons,
`in()` and `isNull()`; it compiles through the same references, predicates and
bindings as `u["name"]`, and the library knows nothing about a declared table.
The compiler checks member names and value types: an integer column takes the
integers it can hold, `bool` takes `bool`, a text column strings, and two
columns compare when their types match or both are integers. Whether the
database has the column and agrees with the type stays with the database. No
macros, ORM mapping, migrations or code generation; typed writes are separate
issues on the same references, UPDATE and DELETE with `sqlNull` in #33 and the
variadic INSERT in #41; `orderBy` and `groupBy` over these columns came in #46, and
result mapping is deliberately not part of it. The comparison of the dynamic, no-macro and macro-assisted forms, with the
measurements, is in the [ADR on the issue](https://github.com/MasterAler/qsqlbuilder/issues/11#issuecomment-7896124718).

The everyday predicates (#45) are clauses of the same system.
`like()` exists for `Column<QString>` alone and binds the pattern as given;
wildcards, escaping and case stay with the caller and the database. `between()`
takes each bound by the comparison rules on its own and renders one predicate
with two bound values, `BETWEEN ? AND ?`. `notIn()` and `isNotNull()` are
`in()` and `isNull()` under `!`, so they render `NOT (… IN (…))` and
`NOT (… IS NULL)`. A matching value wins over a NULL in the list, `7 IN (7, NULL)`
being true; without a match, `IN` and `NOT IN` are both unknown, so a NULL in
the list or in the column selects no row through either. An empty `NOT IN` is
`NOT (1 = 0)`: true for every row with nothing bound, so as the only filter of
a write it targets the whole table.
The `OP::LIKE`, `OP::BETWEEN`, `OP::NOT_IN` and `OP::IS_NOT_NULL` helpers take
a name or a `ColumnRef` the same way. ILIKE, `NOT LIKE` and `NOT BETWEEN`
helpers and string conveniences are left out: `!` covers the two negations.

Predicate clauses (#27, stage 5) move for real and `noexcept`. A moved-from
clause is empty: it builds nothing, and any clause combined with it is empty
too, so a statement that lost its predicate, alone or under `NOT`, `AND` and
`OR`, fails to compile where it is built and never runs without it. An empty
clause is good again once assigned to. `where()`, `having()` and `join()` take
a clause by value and copy a named one, and aggregate detection belongs to the
builders alone.

The builders stay move-only. Their fluent calls are rvalue-qualified and return the builder by value. Builder moves are `noexcept` because they transfer ownership of the shared context and private state through smart pointers. The tests check the public move operations.

The JOIN types and the ORDER BY directions are `enum class Join` and `Order`:
the renderer maps each enumerator to its SQL keyword and refuses, at build time
on every dialect, a value that is none of them. With no `Q_ENUM` left, the
library needs no AUTOMOC.

## 6. Target SQL dialects

Prioritize PostgreSQL and SQLite during core refactoring. Microsoft SQL Server through QODBC is a required target for the supported release; account for OUTPUT INSERTED vs RETURNING, TOP/OFFSET FETCH, driver-appropriate identifiers, type/binary bindings and parameter limits. MySQL is not a release requirement.

In #12 the Query context resolves the dialect from the open driver's DBMS
type or the caller's override. The renderer takes quoting, pagination, JOIN
and INSERT-result capabilities as plain values. SQLite versions before 3.35
reject an INSERT with a requested result. Versions before 3.39 reject RIGHT
JOIN. The context probes and caches the SQLite version when it first builds
a statement that needs either capability. Offline compilation defaults to
PostgreSQL and can take an explicit dialect.

An INSERT asks for no key unless `returning()` names one. The explicit
result preserves Qt's types in a map keyed by the requested column names.

SQL Server (decided in #13) is SQL Server 2012 or later. Pagination requires
an explicit `orderBy()` and rejects negative offsets. It uses
`ORDER BY ... OFFSET ? ROWS FETCH NEXT ? ROWS ONLY` for a positive limit.
For a zero limit it uses `TOP (0)` and keeps the sort order (#58), since
`FETCH NEXT` requires a positive count. A blank sort input fails compilation
on any dialect. Returned columns are
`OUTPUT INSERTED.<column>` before `VALUES`. The compiler refuses what the
server would reject: more than 1000 rows in one VALUES list, and more than
2093 bound values in one statement, a conservative budget for a prepared
statement measured on the tested QODBC configurations against the server's
2100 parameters. QODBC reports no affected-row count for an INSERT that
returned columns, so a count that disagrees with the returned rows is
reported as unknown. The capabilities were measured through QODBC on SQL
Server 2022 with Microsoft ODBC Driver 18, including the binary round trip of
#1; the driver's own limits, which the library reports rather than works
around, are listed in the README.

## 7. Testing and packaging

The public C++ API lives in `QSqlBuilder`, including `QSqlBuilder::OP`. The
`QSqlBuilder::QSqlBuilder` target exposes `include/`, with the umbrella header
and self-contained individual headers under `QSqlBuilder/`. Templates use
helpers under `QSqlBuilder/detail/`. The definitions of the execution context,
SQL fragments and dialect traits stay in the library sources. The standalone
CMake consumer checks the header boundary and uses SQLite in memory.

Pure builder tests compare SQL and bindings, including escaped/qualified identifiers, nested predicates, multi-row INSERT and binding order. Integration tests use disposable SQLite, dedicated PostgreSQL and SQL Server test instances. Track tested versions and feature matrix. Do not run original hard-coded test setup against existing user databases.

Use C++17 and CMake with Qt 5.15 or Qt 6. Expose one namespaced target through the installed package and FetchContent (#17). Propagate the matching Qt Core and Sql dependencies without requiring Qt Test in consuming applications.

Use the same consumer example to verify Conan 2 (#22) and the vcpkg overlay (#23). For external Qt, require an explicit SDK selection and prevent binary reuse across incompatible Qt builds. Keep SDK paths local to the build environment. Test package-manager-provided Qt independently.

Relevant Qt documentation: [QSqlQuery](https://doc.qt.io/qt-6/qsqlquery.html), [QSqlDatabase](https://doc.qt.io/qt-6/qsqldatabase.html), [QSqlDriver](https://doc.qt.io/qt-6/qsqldriver.html).
