#include <QtTest>

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTemporaryDir>
#include <QVariant>
#include <QVersionNumber>

#include <QDate>
#include <QDateTime>
#include <QLoggingCategory>
#include <QTime>

#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <type_traits>

#include "Column.h"
#include "Query.h"
#include "Selector.h"
#include "Inserter.h"
#include "TypedInserter.h"
#include "Deleter.h"
#include "Updater.h"

/*
 * Unit tests for QSqlBuilder.
 *
 * Three groups, none requires an external database or network access:
 * 1. Pure SQL composition tests (OP clauses, CRUD and typed bindings).
 * 2. Builder flow tests against a disposable SQLite database file
 *    created in a temporary directory at runtime.
 * 3. Connection ownership, Query lifetime and thread affinity tests on
 *    disposable named SQLite connections (file-backed or in-memory).
 * 4. Transaction outcomes and write safety tests on the same disposable
 *    connections.
 *
 * Recorded baseline limitations (kept visible instead of hidden):
 * - Qt 5.15.2 bundles SQLite 3.33, while INSERT ... RETURNING needs
 *   SQLite >= 3.35; insert-path tests are skipped there with a message.
 * - Nested transactions are refused by the library on every engine, so the
 *   nested transaction test asserts the refusal.
 */
class sqlbuilder_unit_test : public QObject
{
    Q_OBJECT

public:
    sqlbuilder_unit_test() = default;
    ~sqlbuilder_unit_test() = default;

private slots:
    void initTestCase();
    void cleanup();

    void test_compile_predicates();
    void test_compile_references();
    void test_compile_declared_columns();
    void test_compile_everyday_predicates();
    void test_compile_order_group_distinct();
    void test_compile_aggregates();
    void test_compile_typed_writes();
    void test_compile_typed_insert();
    void test_compile_projection_validation();
    void test_compile_joins();
    void test_compile_join_validation();
    void test_compile_crud();
    void test_compile_validation();
    void test_join_and_order_enums();

    // builder flows on a disposable SQLite database
    void test_insert_returns_requested_columns();
    void test_crud_bindings();
    void test_raw_sql();
    void test_raw_sql_bindings();
    void test_select_basic();
    void test_select_star();
    void test_where_operations();
    void test_select_functions();
    void test_select_projection_names();
    void test_missing_projected_column();
    void test_insert_returning();
    void test_insert_wrong_usage();
    void test_insert_in_transaction();
    void test_update();
    void test_delete();
    void test_transaction_commit();
    void test_transaction_rollback();
    void test_nested_transaction();
    void test_join();
    void test_join_ambiguous_name();
    void test_multiple_joins();
    void test_omitted_projection_with_join();
    void test_join_bare_names();
    void test_join_without_metadata();
    void test_structured_join_chain();
    void test_structured_self_join();
    void test_cross_join();
    void test_right_join();
    void test_structured_having();
    void test_group_order_distinct();
    void test_string_terms_are_identifiers();
    void test_aggregates();
    void test_declared_columns();
    void test_everyday_predicates();
    void test_typed_writes();
    void test_typed_insert();
    void test_dynamic_insert();
    void test_select_all_with_joins();
    void test_select_all_ambiguous_qualifier();
    void test_shorthand_crud();
    void test_error_reporting();

    // connection ownership, Query lifetime and thread affinity
    void test_injected_connection_outlives_queries();
    void test_separate_connections_do_not_mix();
    void test_query_move();
    void test_generators_outlive_temporary_query();
    void test_unusable_connection_rejected();
    void test_connection_closed_under_query();
    void test_removed_connection_never_falls_back();
    void test_connection_thread_affinity();
    void test_foreign_thread_execution_rejected();
    void test_connection_without_owning_thread_rejected();
    void test_transaction_survives_query_reassignment();

    // transaction outcomes and write safety
    void test_transaction_tracks_first_failure();
    void test_transaction_stops_after_failure();
    void test_transaction_failed_call_without_error();
    void test_transaction_participation();
    void test_transaction_ignores_unrelated_failures();
    void test_transaction_exception_rolls_back();
    void test_transaction_finish_failures();
    void test_unconditional_update_requires_opt_in();
    void test_write_result_distinguishes_zero_rows();
    void test_select_result_distinguishes_empty_from_failure();
    void test_transact_takes_named_and_temporary_callbacks();
    void test_legacy_entry_points_removed();
    void test_table_bound_api_removed();

    // #27, step 5: a predicate clause moves for real, and what it leaves never runs
    void test_clause_moves();
    void test_empty_clause_never_runs();
    // ...and logging goes through QLoggingCategory
    void test_logging_categories();
    // ...and a builder is move-only with noexcept moves
    void test_builders_move_noexcept();

private:
    bool exec(const QString& sql);
    QString databaseFile() const;
    QSqlDatabase fixtureDatabase() const;
    QString addConnection(const QString& name, const QString& databaseName);

    QTemporaryDir   m_tempDir;
    QString         m_sqliteVersion;
    bool            m_sqliteAvailable {false};
    bool            m_returningSupported {false};

    static const QString FIXTURE_CONNECTION;
    static const QString TARGET_TABLE;
    static const QString SECOND_TABLE;
    static const QString THIRD_TABLE;
};

const QString sqlbuilder_unit_test::FIXTURE_CONNECTION {QStringLiteral("unit_fixture")};
const QString sqlbuilder_unit_test::TARGET_TABLE  {QStringLiteral("some_object")};
const QString sqlbuilder_unit_test::SECOND_TABLE  {QStringLiteral("other_table")};
const QString sqlbuilder_unit_test::THIRD_TABLE   {QStringLiteral("third_table")};

void sqlbuilder_unit_test::initTestCase()
{
    m_sqliteAvailable = QSqlDatabase::drivers().contains(QStringLiteral("QSQLITE"));
    if (!m_sqliteAvailable)
    {
        qWarning() << "QSQLITE driver is not available, SQLite-backed tests will be skipped";
        return;
    }

    QVERIFY(exec(QStringLiteral("CREATE TABLE some_object ("
                                "_id INTEGER PRIMARY KEY AUTOINCREMENT, "
                                "_otype INTEGER NOT NULL, "
                                "_parent INTEGER, "
                                "guid TEXT NOT NULL, "
                                "name TEXT NOT NULL, "
                                "descr TEXT)")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE third_table ("
                                "_id INTEGER PRIMARY KEY AUTOINCREMENT, "
                                "some_date TEXT NOT NULL DEFAULT CURRENT_DATE)")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE other_table ("
                                "_id INTEGER PRIMARY KEY AUTOINCREMENT, "
                                "some_text TEXT NOT NULL, "
                                "some_fkey INTEGER NOT NULL, "
                                "date_fkey INTEGER)")));

    // _id sequence: 1..5, referenced by the join tests
    QVERIFY(exec(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                "(42, 'GUID_1', 'NAME_1'), "
                                "(42, 'GUID_2', 'NAME_2'), "
                                "(43, 'GUID_3', 'NAME_3'), "
                                "(999, 'GUID_NULLP', 'NULL_PARENT'), "
                                "(1, 'GUID_QUOTE', 'O''Brien')")));
    QVERIFY(exec(QStringLiteral("INSERT INTO third_table (some_date) VALUES "
                                "('2026-01-01'), ('2026-01-02'), ('2026-01-03')")));
    QVERIFY(exec(QStringLiteral("INSERT INTO other_table (some_text, some_fkey, date_fkey) VALUES "
                                "('OT_1', 1, 1), "
                                "('OT_2', 1, 2), "
                                "('OT_3', 2, 3)")));

    {
        Query versionQuery(fixtureDatabase());
        QSqlQuery version = versionQuery.executeSql(QStringLiteral("SELECT sqlite_version();"));
        if (!versionQuery.hasError() && version.next())
            m_sqliteVersion = version.value(0).toString();
    }
    m_returningSupported = QVersionNumber::fromString(m_sqliteVersion) >= QVersionNumber(3, 35);
    if (!m_returningSupported)
        qWarning() << "SQLite" << m_sqliteVersion << "has no INSERT ... RETURNING support (needs >= 3.35);"
                   << "insert-path tests will be skipped (known baseline on Qt 5.15.2, SQLite 3.33)";
    cleanup();
}

    // QSKIP must expand in the test function body: in a helper function its
    // return only leaves the helper and the test keeps running
#define SKIP_WITHOUT_SQLITE() \
    do { \
        if (!m_sqliteAvailable) \
            QSKIP("QSQLITE driver is not available in this Qt build"); \
    } while (false)

#define SKIP_WITHOUT_RETURNING() \
    do { \
        if (!m_returningSupported) \
            QSKIP(qPrintable(QStringLiteral("SQLite %1 (bundled with this Qt) has no INSERT ... RETURNING support, needs >= 3.35") \
                                 .arg(m_sqliteVersion))); \
    } while (false)

/***************************************************************************************/

bool sqlbuilder_unit_test::exec(const QString& sql)
{
    Query query(fixtureDatabase());
    query.executeSql(sql);
    if (query.hasError())
        qWarning() << "SQL failed:" << sql << query.lastError().text();
    return !query.hasError();
}

QString sqlbuilder_unit_test::databaseFile() const
{
    return m_tempDir.path() + QStringLiteral("/qsqlbuilder_unit.sqlite");
}

QSqlDatabase sqlbuilder_unit_test::fixtureDatabase() const
{
    if (QSqlDatabase::contains(FIXTURE_CONNECTION))
        return QSqlDatabase::database(FIXTURE_CONNECTION, false);

    auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), FIXTURE_CONNECTION);
    db.setDatabaseName(databaseFile());
    if (!db.open())
        throw std::runtime_error(db.lastError().text().toStdString());
    return db;
}

void sqlbuilder_unit_test::cleanup()
{
    if (QSqlDatabase::contains(FIXTURE_CONNECTION))
        QSqlDatabase::removeDatabase(FIXTURE_CONNECTION);
}

// Registers and opens a named QSQLITE connection that the test itself owns;
// the caller removes it once every handle to it is gone. Returns an empty
// string when the connection cannot be opened.
QString sqlbuilder_unit_test::addConnection(const QString& name, const QString& databaseName)
{
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    db.setDatabaseName(databaseName);
    return db.open() ? name : QString();
}

namespace
{
void compareStatement(const QSqlBuilder::CompilationResult& result, const QString& sql,
                      const QVariantList& bindings)
{
    const auto* compiled = std::get_if<QSqlBuilder::CompiledQuery>(&result);
    QVERIFY(compiled);
    QCOMPARE(compiled->sql(), sql);
    QCOMPARE(compiled->bindings(), bindings);
    for (int i = 0; i < bindings.size(); ++i)
        QCOMPARE(compiled->bindings().at(i).userType(), bindings.at(i).userType());
}

QVariant typedNullString()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QString>());
#else
    return QVariant(QVariant::String);
#endif
}

// One named column of every returned row, in row order
QVariantList returnedColumn(const QList<QVariantMap>& rows, const QString& name)
{
    QVariantList values;
    for (const QVariantMap& row : rows)
        values.append(row.value(name));
    return values;
}


// Declared the way the README shows: a plain struct per table, one instance per table
// reference, the alias bound in the constructor, the struct standing in for its table.
struct Users
{
    explicit Users(QString alias = {})
        : table(QSqlBuilder::aliased(QStringLiteral("users"), alias)) {}

    QSqlBuilder::TableRef table;
    QSqlBuilder::Column<qlonglong> id     {table, "id"};
    QSqlBuilder::Column<QString>   name   {table, "name"};
    QSqlBuilder::Column<qlonglong> roleId {table, "role_id"};
    QSqlBuilder::Column<bool>      active {table, "active"};

    operator QSqlBuilder::TableRef() const { return table; }
};

struct Roles
{
    explicit Roles(QString alias = {})
        : table(QSqlBuilder::aliased(QStringLiteral("roles"), alias)) {}

    QSqlBuilder::TableRef table;
    QSqlBuilder::Column<qlonglong> id    {table, "id"};
    QSqlBuilder::Column<QString>   title {table, "title"};

    operator QSqlBuilder::TableRef() const { return table; }
};

// Whether an operator exists for two operands is decided in these trailing return types,
// where a missing one is a substitution failure, which is_invocable reports; the bodies
// are never instantiated.
struct Compares
{
    template <typename Left, typename Right>
    auto operator()(const Left& left, const Right& right) const -> decltype(left == right);
};

struct Orders
{
    template <typename Left, typename Right>
    auto operator()(const Left& left, const Right& right) const -> decltype(left < right);
};

// The same for an assignment: the type set() returns, decided without instantiating
// either body, is Updater for an accepted value and QSqlBuilderInternal::Rejected
// for a refused one.
struct Assigns
{
    template <typename Column, typename Value>
    auto operator()(const Column& column, const Value& value) const
        -> decltype(std::declval<Updater&&>().set(column, value));
};

struct AssignsInPlace
{
    template <typename Column, typename Value>
    auto operator()(const Column& column, const Value& value) const
        -> decltype(std::declval<Updater&>().set(column, value));
};

// The type a Type<T> tag stands for, in a decltype
template <typename T>
T typeOf(QSqlBuilderInternal::Type<T>);

// A table for the typed writes, declared with the columns they use alone
struct Members
{
    explicit Members(QString alias = {})
        : table(QSqlBuilder::aliased(QStringLiteral("members"), alias)) {}

    QSqlBuilder::TableRef table;
    QSqlBuilder::Column<qlonglong> id     {table, "id"};
    QSqlBuilder::Column<QString>   name   {table, "name"};
    QSqlBuilder::Column<qlonglong> roleId {table, "role_id"};
    QSqlBuilder::Column<bool>      active {table, "active"};

    operator QSqlBuilder::TableRef() const { return table; }
};

// The same for a typed insert: what insert(), values(), returning(), build() and execute()
// return, decided without instantiating a body. A refused values() is Rejected; a builder
// without a row has no build(), execute() or returning() to find.
struct Inserts
{
    template <typename Query, typename Table, typename... Columns>
    auto operator()(const Query& query, const Table& table, const Columns&... columns) const
        -> decltype(query.insert(table, columns...));
};

struct Values
{
    template <typename Builder, typename... Args>
    auto operator()(Builder&& builder, Args&&... args) const
        -> decltype(std::move(builder).values(std::forward<Args>(args)...));
};

struct ValuesInPlace
{
    template <typename Builder, typename... Args>
    auto operator()(Builder& builder, Args&&... args) const -> decltype(builder.values(std::forward<Args>(args)...));
};

struct Returns
{
    template <typename Builder, typename Columns>
    auto operator()(Builder&& builder, Columns&& columns) const
        -> decltype(std::move(builder).returning(std::forward<Columns>(columns)));
};

struct Builds
{
    template <typename Builder>
    auto operator()(const Builder& builder) const -> decltype(builder.build());
};

struct Executes
{
    template <typename Builder>
    auto operator()(Builder&& builder) const -> decltype(std::move(builder).execute());
};

struct Performs
{
    template <typename Builder>
    auto operator()(Builder&& builder) const -> decltype(std::move(builder).perform());
};

// Whether a member is still there, each decided in a trailing return type, so that its
// absence is a substitution failure is_invocable reports
struct RawSqlOf
{
    template <typename Owner, typename Sql>
    auto operator()(const Owner& owner, const Sql& sql) const -> decltype(owner.performSQL(sql));
};

struct TransactionOf
{
    template <typename Owner, typename Callback>
    auto operator()(Owner& owner, Callback&& callback) const
        -> decltype(owner.withTransaction(std::forward<Callback>(callback)));
};

struct GeneratedIdOf
{
    template <typename Owner>
    auto operator()(const Owner& owner) const -> decltype(owner.generatedId);
};

// Whether a call is still there, each decided in a trailing return type as well
struct Selects
{
    template <typename Owner, typename... Args>
    auto operator()(const Owner& owner, Args&&... args) const -> decltype(owner.select(std::forward<Args>(args)...));
};

struct Updates
{
    template <typename Owner, typename... Args>
    auto operator()(const Owner& owner, Args&&... args) const -> decltype(owner.update(std::forward<Args>(args)...));
};

struct Deletes
{
    template <typename Owner, typename... Args>
    auto operator()(const Owner& owner, Args&&... args) const -> decltype(owner.delete_(std::forward<Args>(args)...));
};

struct DeleteFroms
{
    template <typename Owner, typename... Args>
    auto operator()(const Owner& owner, Args&&... args) const -> decltype(owner.deleteFrom(std::forward<Args>(args)...));
};

struct TableNameOf
{
    template <typename Owner>
    auto operator()(const Owner& owner) const -> decltype(owner.tableName());
};

struct ColumnNamesOf
{
    template <typename Owner>
    auto operator()(const Owner& owner) const -> decltype(owner.columnNames());
};

struct PrimaryKeyNameOf
{
    template <typename Owner>
    auto operator()(const Owner& owner) const -> decltype(owner.primaryKeyName());
};

struct TableColumnNamesOf
{
    template <typename Owner>
    auto operator()(const Owner& owner, const QString& table) const -> decltype(owner.tableColumnNames(table));
};

// ...and on a builder used as an rvalue, as the fluent calls are
struct RvalueSorts
{
    template <typename Owner, typename... Args>
    auto operator()(Owner&& owner, Args&&... args) const
        -> decltype(std::forward<Owner>(owner).orderBy(std::forward<Args>(args)...));
};

struct RvalueGroups
{
    template <typename Owner, typename... Args>
    auto operator()(Owner&& owner, Args&&... args) const
        -> decltype(std::forward<Owner>(owner).groupBy(std::forward<Args>(args)...));
};

struct RvalueHavings
{
    template <typename Owner, typename... Args>
    auto operator()(Owner&& owner, Args&&... args) const
        -> decltype(std::forward<Owner>(owner).having(std::forward<Args>(args)...));
};

// Whether where() takes a clause as given, a named one without std::move included
struct Wheres
{
    template <typename Owner, typename Clause>
    auto operator()(Owner&& owner, Clause&& clause) const
        -> decltype(std::forward<Owner>(owner).where(std::forward<Clause>(clause)));
};

// Whether a clause tells in public whether it holds an aggregate
struct AsksAggregate
{
    template <typename Clause>
    auto operator()(const Clause& clause) const -> decltype(clause.hasAggregate());
};

// Whether a builder is move-only and both of its moves are noexcept by type
template <typename Builder>
inline constexpr bool movesCleanly = std::is_move_constructible_v<Builder>
    && std::is_move_assignable_v<Builder>
    && std::is_nothrow_move_constructible_v<Builder>
    && std::is_nothrow_move_assignable_v<Builder>
    && !std::is_copy_constructible_v<Builder>
    && !std::is_copy_assignable_v<Builder>;

// An empty clause: a predicate after std::move handed it over, as a builder leaves it
OP::Clause emptyClause()
{
    auto clause = OP::EQ("id", 1);
    const auto taken = std::move(clause);
    Q_UNUSED(taken)
    return clause;
}

// What the library logs while the capture is alive; QtTest's own handler is back afterwards
class MessageCapture
{
public:
    struct Message
    {
        QtMsgType type;
        QString category;
        QString text;
    };

    MessageCapture() : previous(qInstallMessageHandler(&record)) { messages.clear(); }
    ~MessageCapture() { qInstallMessageHandler(previous); }
    MessageCapture(const MessageCapture&) = delete;
    MessageCapture& operator=(const MessageCapture&) = delete;

    // The texts logged in a category since the capture began
    static QStringList textsOf(const char* category)
    {
        QStringList texts;
        for (const Message& message : messages)
            if (message.category == QLatin1String(category))
                texts.append(message.text);
        return texts;
    }

    static QList<Message> messages;

private:
    static void record(QtMsgType type, const QMessageLogContext& context, const QString& text)
    {
        messages.append(Message{type, QString::fromLatin1(context.category), text});
    }

    QtMessageHandler previous;
};

QList<MessageCapture::Message> MessageCapture::messages;

// Logging rules for the rest of the scope, and the defaults back when it ends, whatever way
// it ends
class LoggingRules
{
public:
    explicit LoggingRules(const QString& rules) { QLoggingCategory::setFilterRules(rules); }
    ~LoggingRules() { QLoggingCategory::setFilterRules(QString()); }
    LoggingRules(const LoggingRules&) = delete;
    LoggingRules& operator=(const LoggingRules&) = delete;
};

// A named connection of a test, removed when the scope ends, whatever way it ends
struct RemoveConnection
{
    explicit RemoveConnection(QString connectionName) : name(std::move(connectionName)) {}
    ~RemoveConnection()
    {
        if (QSqlDatabase::contains(name))
            QSqlDatabase::removeDatabase(name);
    }

    QString name;
};

// Whether a type can be iterated or indexed like a container
struct Begins
{
    template <typename Range>
    auto operator()(const Range& range) const -> decltype(range.begin());
};

struct SubscriptOf
{
    template <typename Range>
    auto operator()(const Range& range, int index) const -> decltype(range[index]);
};

// A refused typed insert: build() says why, execute() reports the same as a compile error,
// and nothing reaches the driver
template <typename Builder>
bool refusedInsert(Builder& builder, const QString& expected)
{
    const auto built = builder.build();
    const auto* error = std::get_if<QSqlBuilder::CompileError>(&built);
    const auto result = std::move(builder).execute();
    return error && error->message.contains(expected)
        && result.status == QSqlBuilder::ExecutionResult::Status::CompileError
        && result.rowsAffected == -1
        && result.error.databaseText().contains(expected);
}

// A table for the typed insert, with the columns it uses
struct Accounts
{
    explicit Accounts(QString alias = {})
        : table(QSqlBuilder::aliased(QStringLiteral("accounts"), alias)) {}

    QSqlBuilder::TableRef table;
    QSqlBuilder::Column<qlonglong> id     {table, "id"};
    QSqlBuilder::Column<QString>   name   {table, "name"};
    QSqlBuilder::Column<qlonglong> roleId {table, "role_id"};
    QSqlBuilder::Column<bool>      active {table, "active"};

    operator QSqlBuilder::TableRef() const { return table; }
};

QVariant typedNullLongLong()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<qlonglong>());
#else
    return QVariant(QVariant::LongLong);
#endif
}

// A table for the everyday predicates (issue #45), declared with the columns they use
struct People
{
    explicit People(QString alias = {})
        : table(QSqlBuilder::aliased(QStringLiteral("people"), alias)) {}

    QSqlBuilder::TableRef table;
    QSqlBuilder::Column<qlonglong> id     {table, "id"};
    QSqlBuilder::Column<QString>   name   {table, "name"};
    QSqlBuilder::Column<QString>   email  {table, "email"};
    QSqlBuilder::Column<qlonglong> age    {table, "age"};
    QSqlBuilder::Column<qlonglong> roleId {table, "role_id"};
    QSqlBuilder::Column<bool>      active {table, "active"};

    operator QSqlBuilder::TableRef() const { return table; }
};
}

void sqlbuilder_unit_test::test_compile_predicates()
{
    const auto null = typedNullString();
    compareStatement(OP::EQ("a", null).build(), QStringLiteral("\"a\" = ?"), {null});
    compareStatement(OP::NEQ("a", null).build(), QStringLiteral("\"a\" != ?"), {null});
    compareStatement(OP::LT("a", 3).build(), QStringLiteral("\"a\" < ?"), {3});
    compareStatement(OP::GT("a", 4).build(), QStringLiteral("\"a\" > ?"), {4});
    compareStatement(OP::LE("a", 5).build(), QStringLiteral("\"a\" <= ?"), {5});
    compareStatement(OP::GE("a", 6).build(), QStringLiteral("\"a\" >= ?"), {6});
    compareStatement(OP::IN("a", {1, null}).build(), QStringLiteral("\"a\" IN (?, ?)"), {1, null});
    compareStatement(OP::IN("a", {}).build(), QStringLiteral("1 = 0"), {});
    compareStatement((!OP::IS_NULL("a")).build(), QStringLiteral("NOT (\"a\" IS NULL)"), {});
    compareStatement(OP::EQ("a\"b", QStringLiteral("r.id")).build(), QStringLiteral("\"a\"\"b\" = ?"),
                     {QStringLiteral("r.id")});
    compareStatement(OP::Clause::trustedSql(QStringLiteral("abs(a) > b")).build(),
                     QStringLiteral("abs(a) > b"), {});

    // The everyday predicates for names and references: LIKE binds one value, BETWEEN two in
    // caller order, and NOT IN and IS NOT NULL are the negated clauses
    compareStatement(OP::LIKE("a", "x%").build(), QStringLiteral("\"a\" LIKE ?"), {QStringLiteral("x%")});
    compareStatement(OP::LIKE("a.b", QStringLiteral("r.id")).build(), QStringLiteral("\"a\".\"b\" LIKE ?"),
                     {QStringLiteral("r.id")});
    compareStatement(OP::LIKE(QSqlBuilder::ColumnRef("a\"b"), QStringLiteral("100%")).build(),
                     QStringLiteral("\"a\"\"b\" LIKE ?"), {QStringLiteral("100%")});
    compareStatement(OP::BETWEEN("a", 1, null).build(), QStringLiteral("\"a\" BETWEEN ? AND ?"), {1, null});
    compareStatement(OP::BETWEEN(QSqlBuilder::ColumnRef("a.b"), 2, 3).build(),
                     QStringLiteral("\"a.b\" BETWEEN ? AND ?"), {2, 3});
    compareStatement(OP::NOT_IN("a", {1, null}).build(), QStringLiteral("NOT (\"a\" IN (?, ?))"), {1, null});
    compareStatement(OP::NOT_IN("a", {}).build(), QStringLiteral("NOT (1 = 0)"), {});
    compareStatement(OP::NOT_IN(QSqlBuilder::ColumnRef("a.b"), {4}).build(),
                     QStringLiteral("NOT (\"a.b\" IN (?))"), {4});
    compareStatement(OP::IS_NOT_NULL("a").build(), QStringLiteral("NOT (\"a\" IS NULL)"), {});
    compareStatement(OP::IS_NOT_NULL(QSqlBuilder::ColumnRef("a.b")).build(),
                     QStringLiteral("NOT (\"a.b\" IS NULL)"), {});
    // ...as ! is of any clause
    compareStatement((!OP::LIKE("a", "x%")).build(), QStringLiteral("NOT (\"a\" LIKE ?)"),
                     {QStringLiteral("x%")});
    compareStatement((!OP::BETWEEN("a", 1, 2)).build(), QStringLiteral("NOT (\"a\" BETWEEN ? AND ?)"), {1, 2});
    compareStatement((OP::BETWEEN("a", 1, 2) || !OP::LIKE("b", "x")).build(),
                     QStringLiteral("(\"a\" BETWEEN ? AND ?) OR (NOT (\"b\" LIKE ?))"), {1, 2, QStringLiteral("x")});

    const auto compilation = OP::EQ("a", null).build();
    const auto* compiled = std::get_if<QSqlBuilder::CompiledQuery>(&compilation);
    QVERIFY(compiled);
    QVERIFY(compiled->bindings().first().isNull());
}

void sqlbuilder_unit_test::test_compile_references()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const auto predicate = [] {
        const auto users = TableRef::qualified({"main", "order"}).as("u");
        auto roles = TableRef("roles").as("r");
        const auto id = roles["id"];
        const auto moved = std::move(roles);
        return (users["role_id"] == id) && !(users["name"] == "r.id") && OP::IS_NULL(moved["deleted"]);
    }();
    compareStatement(predicate.build(), QStringLiteral(
        "((\"u\".\"role_id\" = \"r\".\"id\") AND (NOT (\"u\".\"name\" = ?))) AND (\"r\".\"deleted\" IS NULL)"),
        {QStringLiteral("r.id")});

    const auto table = TableRef::qualified({"main", "order"}).as("u\"x");
    const auto bound = QVariant::fromValue(qlonglong{5000000000});
    const QString name = QStringLiteral(" r.id ");
    const auto filter = (table["select"] == name) || (table["select"] != bound);
    auto query = Selector(table, {ColumnRef("col.name").as("out.name"), RawSql("COUNT(*)").as("total")}).where(filter);
    compareStatement(query.build(), QStringLiteral(
        "SELECT \"u\"\"x\".\"col.name\" AS \"out.name\", COUNT(*) AS \"total\" FROM \"main\".\"order\" AS \"u\"\"x\" "
        "WHERE (\"u\"\"x\".\"select\" = ?) OR (\"u\"\"x\".\"select\" != ?);"), {name, bound});
    compareStatement((ColumnRef("a.b") != table["select"]).build(),
                     QStringLiteral("\"a.b\" != \"u\"\"x\".\"select\""), {});
    compareStatement(OP::LT(table["a.b"], bound).build(), QStringLiteral("\"u\"\"x\".\"a.b\" < ?"), {bound});

    // The shorthand takes one identifier per name: a dot in a name belongs to the name, and a
    // qualification is spelled with TableRef::qualified and the table's own references
    compareStatement(Selector("main.users", {"users.id", "select"})
                         .where(OP::EQ("id", "r.id")).build(),
                     QStringLiteral("SELECT \"main.users\".\"users.id\", \"main.users\".\"select\" "
                                    "FROM \"main.users\" WHERE \"id\" = ?;"),
                     {QStringLiteral("r.id")});
    const auto users = TableRef::qualified({"main", "users"});
    compareStatement(Selector(users, {users["id"], ColumnRef("select")}).where(users["id"] == name).build(),
                     QStringLiteral("SELECT \"main\".\"users\".\"id\", \"main\".\"users\".\"select\" "
                                    "FROM \"main\".\"users\" WHERE \"main\".\"users\".\"id\" = ?;"),
                     {name});
    // A name is never taken for SQL: * is a column called that, and every column is RawSql
    compareStatement(Selector("main.users", {"*"}).build(),
                     QStringLiteral("SELECT \"main.users\".\"*\" FROM \"main.users\";"), {});
    compareStatement(Selector(users, {RawSql("*")}).build(),
                     QStringLiteral("SELECT * FROM \"main\".\"users\";"), {});
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_typed_insert()
{
    using namespace QSqlBuilder;
    using QSqlBuilderInternal::Rejected;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    // The columns fix the type of the builder, and so of every later row: the arity and each
    // value are checked before anything is bound, and a refused call is named, never untyped
    using Full = TypedInserter<QString, bool, qlonglong>;
    using Rows = TypedRowInserter<QString, bool, qlonglong>;
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, Users, Column<QString>, Column<bool>, Column<qlonglong>>, Full>);
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, TableRef, Column<QString>>, TypedInserter<QString>>);
    // The shorthand keeps its callers on either Qt: a QList<QString> is a QStringList on Qt 6
    // and converts to one on Qt 5
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, const char*, QStringList>, Inserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, const char*, QList<QString>>, Inserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, const char*, bool, int>, Rows>);        // widened
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, QString, bool, SqlNull>, Rows>);         // typed NULL
    static_assert(std::is_same_v<std::invoke_result_t<Values, Rows, const char*, bool, int>, Rows>);         // a later row
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, const char*, bool>, Rejected>);          // too few
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, const char*, bool, int, int>, Rejected>);// too many
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, int, bool, int>, Rejected>);             // a number for the text column
    static_assert(std::is_same_v<std::invoke_result_t<Values, Rows, const char*, int, bool>, Rejected>);     // the second row swapped
    static_assert(std::is_same_v<std::invoke_result_t<Values, TypedInserter<int>, qlonglong>, Rejected>);    // narrowing
    static_assert(std::is_same_v<std::invoke_result_t<Values, TypedInserter<double>, qlonglong>, Rejected>);
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, QVariant, bool, int>, Rejected>);        // QVariant included
    static_assert(std::is_same_v<std::invoke_result_t<Values, Full, QString, bool, Column<qlonglong>>, Rejected>); // a column is no value
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, Users>, Rejected>);                    // no column
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, Users, const char*>, Rejected>);       // a name where a column goes
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, QString, Column<QString>>, Rejected>); // a table name string

    // Two states: nothing is built, run or returned before a row is in; the row state takes
    // no perform(); both are rvalue-only
    static_assert(!std::is_invocable_v<Builds, Full>);
    static_assert(!std::is_invocable_v<Executes, Full>);
    static_assert(!std::is_invocable_v<Returns, Full, std::initializer_list<ColumnRef>>);
    static_assert(std::is_invocable_r_v<Rows, Returns, Rows, std::initializer_list<ColumnRef>>);
    static_assert(std::is_invocable_v<Builds, Rows>);
    static_assert(std::is_invocable_v<Executes, Rows>);
    static_assert(!std::is_invocable_v<Performs, Rows>);
    static_assert(!std::is_invocable_v<ValuesInPlace, Full, const char*, bool, int>);
    // ...and the row state is not to be made by hand either: its only constructor is private,
    // so a TypedRowInserter comes from values() alone, as a RowInserter does
    static_assert(!std::is_constructible_v<Rows, RowInserter> && !std::is_default_constructible_v<Rows>);

    const Users u;
    const Roles r;
    const auto nullRole = QSqlBuilderInternal::AssignmentBinding<Column<qlonglong>>::bind(SqlNull{});

    // The README shape, compiled offline: fields in the order given, which is not alphabetical
    // here, rows in the order of the calls, the integers widened to the column's type and the
    // NULL typed by the column
    auto insert = TypedInserter(u, u.name, u.active, u.roleId).values("Alice", true, 42).values("Bob", false, sqlNull);
    const QVariantList rows{QStringLiteral("Alice"), true, QVariant::fromValue(qlonglong{42}),
                            QStringLiteral("Bob"), false, nullRole};
    compareStatement(insert.build(), QStringLiteral(
        "INSERT INTO \"users\" (\"name\", \"active\", \"role_id\") VALUES (?, ?, ?), (?, ?, ?);"), rows);
    compareStatement(insert.build(Dialect::PostgreSQL), QStringLiteral(
        "INSERT INTO \"users\" (\"name\", \"active\", \"role_id\") VALUES (?, ?, ?), (?, ?, ?);"), rows);
    compareStatement(insert.build(Dialect::SQLite), QStringLiteral(
        "INSERT INTO \"users\" (\"name\", \"active\", \"role_id\") VALUES (?, ?, ?), (?, ?, ?);"), rows);
    compareStatement(insert.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [users] ([name], [active], [role_id]) VALUES (?, ?, ?), (?, ?, ?);"), rows);

    // returning(): references of the target, rendered by each dialect as the string form is
    auto returned = TypedInserter(u, u.name, u.active, u.roleId).values("Alice", true, 42).returning({u.id, u.name});
    const QVariantList first{QStringLiteral("Alice"), true, QVariant::fromValue(qlonglong{42})};
    compareStatement(returned.build(), QStringLiteral(
        "INSERT INTO \"users\" (\"name\", \"active\", \"role_id\") VALUES (?, ?, ?) RETURNING \"id\", \"name\";"), first);
    compareStatement(returned.build(Dialect::SQLite), QStringLiteral(
        "INSERT INTO \"users\" (\"name\", \"active\", \"role_id\") VALUES (?, ?, ?) RETURNING `id`, `name`;"), first);
    compareStatement(returned.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [users] ([name], [active], [role_id]) OUTPUT INSERTED.[id], INSERTED.[name] VALUES (?, ?, ?);"), first);

    // Each identifier component is quoted on its own, in the target as in the fields
    const auto app = TableRef::qualified({"app", "us\"ers"});
    compareStatement(TypedInserter(app, Column<QString>(app, "na.me")).values("x").build(),
                     QStringLiteral("INSERT INTO \"app\".\"us\"\"ers\" (\"na.me\") VALUES (?);"), {QStringLiteral("x")});
    compareStatement(TypedInserter(app, Column<QString>(app, "na.me")).values("x").build(Dialect::SqlServer),
                     QStringLiteral("INSERT INTO [app].[us\"ers] ([na.me]) VALUES (?);"), {QStringLiteral("x")});

    // What a build refuses
    const auto refusal = [](const QSqlBuilder::CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<QSqlBuilder::CompileError>(&result);
        return error && error->message.contains(expected);
    };
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
        QVERIFY2(refusal(TypedInserter(Users("u"), u.name).values("x").build(dialect), QStringLiteral("aliased")),
                 "an aliased INSERT target compiled");
    QVERIFY2(refusal(TypedInserter(u, r.title).values("x").build(), QStringLiteral("roles.title")),
             "a column of another table reference compiled into the fields");
    QVERIFY2(refusal(TypedInserter(u, Roles("users").title).values("x").build(), QStringLiteral("users.title")),
             "a column of an aliased reference spelled like the target compiled into the fields");
    QVERIFY2(refusal(TypedInserter(u, u.name, u.name).values("a", "b").build(), QStringLiteral("Duplicate INSERT column: name")),
             "the same field twice compiled");
    const Column<QString> upper(u.table, "NAME");
    QVERIFY2(refusal(TypedInserter(u, u.name, upper).values("a", "b").build(Dialect::SQLite),
                     QStringLiteral("Duplicate INSERT column: NAME")),
             "name and NAME compiled as two fields for SQLite");
    compareStatement(TypedInserter(u, u.name, upper).values("a", "b").build(),
                     QStringLiteral("INSERT INTO \"users\" (\"name\", \"NAME\") VALUES (?, ?);"),
                     {QStringLiteral("a"), QStringLiteral("b")});
    // ...and in the returned columns: another reference, the same one twice, none at all
    QVERIFY2(refusal(TypedInserter(u, u.name).values("a").returning({u.id, r.title}).build(), QStringLiteral("roles.title")),
             "a returned column of another table reference compiled");
    QVERIFY2(refusal(TypedInserter(u, u.name).values("a").returning({u.id, u.id}).build(),
                     QStringLiteral("Duplicate INSERT result column: id")),
             "the same returned column twice compiled");
    QVERIFY2(refusal(TypedInserter(u, u.name).values("a").returning({}).build(),
                     QStringLiteral("returning() requires at least one column")),
             "an empty returning() compiled");
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_projection_validation()
{
    using namespace QSqlBuilder;
    const auto table = TableRef("users").as("u");
    // A name is one identifier, quoted as it is spelled, SQL-looking text included
    compareStatement(Selector("a..b", {"id"}).build(), QStringLiteral("SELECT \"a..b\".\"id\" FROM \"a..b\";"), {});
    compareStatement(Selector("users", {"COUNT(*)"}).build(),
                     QStringLiteral("SELECT \"users\".\"COUNT(*)\" FROM \"users\";"), {});
    compareStatement(Selector("users", {"id AS name"}).build(),
                     QStringLiteral("SELECT \"users\".\"id AS name\" FROM \"users\";"), {});
    QVERIFY(std::holds_alternative<CompileError>(Selector(table.as(""), {table["id"]}).build()));
    QVERIFY(std::holds_alternative<CompileError>(Selector(table, {table["id"].as(" ")}).build()));
    QVERIFY(std::holds_alternative<CompileError>(Selector(table, {RawSql(" ")}).build()));
    QVERIFY(std::holds_alternative<CompileError>(OP::EQ("a..b", 1).build()));
    QVERIFY(std::holds_alternative<CompileError>(OP::LIKE("a..b", "x").build()));
    QVERIFY(std::holds_alternative<CompileError>(OP::BETWEEN("a..b", 1, 2).build()));
    QVERIFY(std::holds_alternative<CompileError>(OP::NOT_IN("a..b", {1}).build()));
    QVERIFY(std::holds_alternative<CompileError>(OP::IS_NOT_NULL("a..b").build()));
    QVERIFY(std::holds_alternative<CompileError>(
        (ColumnRef(QStringLiteral("a\0b")) == QVariant(1)).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Selector(table, {table["id"], ColumnRef::qualified({"r", "id"})}).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Selector(table, {table["id"], RawSql("0").as("id")}).build()));
}

void sqlbuilder_unit_test::test_compile_declared_columns()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    // The rule behind every comparison: an integer column takes the integers it can hold
    static_assert(QSqlBuilderInternal::acceptsValue<qlonglong, int>);
    static_assert(QSqlBuilderInternal::acceptsValue<qlonglong, uint>);
    static_assert(QSqlBuilderInternal::acceptsValue<qlonglong, qlonglong>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qlonglong, double>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qlonglong, float>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qlonglong, bool>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qlonglong, char>);
    static_assert(!QSqlBuilderInternal::acceptsValue<int, qlonglong>);
    static_assert(!QSqlBuilderInternal::acceptsValue<uint, int>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qlonglong, QString>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qlonglong, QVariant>);
    // ...holds for the whole range of the value: nothing signed goes to an unsigned column
    static_assert(QSqlBuilderInternal::acceptsValue<qulonglong, uint>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qulonglong, int>);
    static_assert(!QSqlBuilderInternal::acceptsValue<qulonglong, qlonglong>);
    static_assert(QSqlBuilderInternal::acceptsValue<bool, bool>);
    static_assert(!QSqlBuilderInternal::acceptsValue<bool, int>);
    static_assert(QSqlBuilderInternal::acceptsValue<double, double>);
    static_assert(QSqlBuilderInternal::acceptsValue<double, int>);
    static_assert(!QSqlBuilderInternal::acceptsValue<double, qlonglong>);
    static_assert(!QSqlBuilderInternal::acceptsValue<double, bool>);
    static_assert(QSqlBuilderInternal::acceptsValue<QString, const char*>);
    static_assert(QSqlBuilderInternal::acceptsValue<QString, QString>);
    static_assert(!QSqlBuilderInternal::acceptsValue<QString, int>);
    static_assert(!QSqlBuilderInternal::acceptsValue<QString, std::nullptr_t>);
    static_assert(QSqlBuilderInternal::acceptsValue<QDateTime, QDateTime>);
    static_assert(!QSqlBuilderInternal::acceptsValue<QDateTime, QString>);
    static_assert(QSqlBuilderInternal::comparableColumns<qlonglong, int>);
    static_assert(QSqlBuilderInternal::comparableColumns<uint, qlonglong>);
    static_assert(QSqlBuilderInternal::comparableColumns<QString, QString>);
    static_assert(!QSqlBuilderInternal::comparableColumns<qlonglong, bool>);
    static_assert(!QSqlBuilderInternal::comparableColumns<double, qlonglong>);
    static_assert(!QSqlBuilderInternal::comparableColumns<QString, qlonglong>);

    // ...which makes the accepted comparisons clauses...
    static_assert(std::is_same_v<decltype(Users("u").id == 5), OP::Clause>);
    static_assert(std::is_same_v<decltype(Users("u").id == Users("x").id), OP::Clause>);
    static_assert(std::is_same_v<decltype(Users("u").name == "Ann"), OP::Clause>);
    static_assert(std::is_same_v<decltype(Users("u").active == true), OP::Clause>);
    // ...and leaves a value of another type without an operator when it stands on the left
    static_assert(std::is_invocable_v<Compares, int, Column<qlonglong>>);
    static_assert(!std::is_invocable_v<Compares, QString, Column<qlonglong>>);
    static_assert(!std::is_invocable_v<Compares, int, Column<bool>>);
    static_assert(!std::is_invocable_v<Compares, double, Column<qlonglong>>);
    static_assert(std::is_invocable_v<Orders, int, Column<qlonglong>>);
    static_assert(!std::is_invocable_v<Orders, const char*, Column<qlonglong>>);
    // ...while an accepted value is taken from either side, exact or widened
    static_assert(std::is_invocable_v<Compares, Column<qlonglong>, int>);
    static_assert(std::is_invocable_v<Compares, int, Column<qlonglong>>);
    static_assert(std::is_invocable_v<Compares, qlonglong, Column<qlonglong>>);
    static_assert(std::is_invocable_v<Orders, qlonglong, Column<qlonglong>>);

    const Users u("u");
    const Users manager("m");
    const Roles r("r");

    // qualified by the alias, or by the table name without one
    compareStatement((u.id == 5).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(5)});
    compareStatement((Users().id == 5).build(), QStringLiteral("\"users\".\"id\" = ?"), {qlonglong(5)});

    // the binding is the column's type, whatever integer or literal the value was
    compareStatement((u.id > 100).build(), QStringLiteral("\"u\".\"id\" > ?"), {qlonglong(100)});
    const uint roleId = 7;
    compareStatement((u.roleId == roleId).build(), QStringLiteral("\"u\".\"role_id\" = ?"), {qlonglong(7)});
    compareStatement((u.active == true).build(), QStringLiteral("\"u\".\"active\" = ?"), {true});
    compareStatement((u.name == "O'Brien").build(), QStringLiteral("\"u\".\"name\" = ?"),
                     {QStringLiteral("O'Brien")});

    // equality reads the same from both sides, with an exact value and with a widened one
    const qlonglong id = 7;
    const QString name = QStringLiteral("Ann");
    compareStatement((u.id == id).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(7)});
    compareStatement((id == u.id).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(7)});
    compareStatement((u.id != id).build(), QStringLiteral("\"u\".\"id\" != ?"), {qlonglong(7)});
    compareStatement((id != u.id).build(), QStringLiteral("\"u\".\"id\" != ?"), {qlonglong(7)});
    compareStatement((u.id == 5).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(5)});
    compareStatement((5 == u.id).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(5)});
    compareStatement((u.id != 5).build(), QStringLiteral("\"u\".\"id\" != ?"), {qlonglong(5)});
    compareStatement((5 != u.id).build(), QStringLiteral("\"u\".\"id\" != ?"), {qlonglong(5)});
    compareStatement((true == u.active).build(), QStringLiteral("\"u\".\"active\" = ?"), {true});
    compareStatement((false != u.active).build(), QStringLiteral("\"u\".\"active\" != ?"), {false});
    compareStatement((name == u.name).build(), QStringLiteral("\"u\".\"name\" = ?"), {name});
    compareStatement((name != u.name).build(), QStringLiteral("\"u\".\"name\" != ?"), {name});

    // the value on the left mirrors the operator
    compareStatement((7 == u.id).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(7)});
    compareStatement((7 != u.id).build(), QStringLiteral("\"u\".\"id\" != ?"), {qlonglong(7)});
    compareStatement((7 < u.id).build(), QStringLiteral("\"u\".\"id\" > ?"), {qlonglong(7)});
    compareStatement((7 <= u.id).build(), QStringLiteral("\"u\".\"id\" >= ?"), {qlonglong(7)});
    compareStatement((7 > u.id).build(), QStringLiteral("\"u\".\"id\" < ?"), {qlonglong(7)});
    compareStatement((7 >= u.id).build(), QStringLiteral("\"u\".\"id\" <= ?"), {qlonglong(7)});

    compareStatement(u.id.in({1, 2, 3}).build(), QStringLiteral("\"u\".\"id\" IN (?, ?, ?)"),
                     {qlonglong(1), qlonglong(2), qlonglong(3)});
    compareStatement(u.id.in(QList<qlonglong>()).build(), QStringLiteral("1 = 0"), {});
    // an empty braced list is an empty list of any column's values
    compareStatement(u.id.in({}).build(), QStringLiteral("1 = 0"), {});
    compareStatement(u.active.in({}).build(), QStringLiteral("1 = 0"), {});
    compareStatement(u.name.in({}).build(), QStringLiteral("1 = 0"), {});
    compareStatement(u.name.in({"Ann", "Bob"}).build(), QStringLiteral("\"u\".\"name\" IN (?, ?)"),
                     {QStringLiteral("Ann"), QStringLiteral("Bob")});
    compareStatement(u.name.in({QStringLiteral("Ann"), QString("Bob")}).build(),
                     QStringLiteral("\"u\".\"name\" IN (?, ?)"), {QStringLiteral("Ann"), QStringLiteral("Bob")});
    compareStatement(u.name.in({}).build(), QStringLiteral("1 = 0"), {});
    compareStatement(u.name.isNull().build(), QStringLiteral("\"u\".\"name\" IS NULL"), {});

    // a floating-point column binds doubles, from an integer or a float alike
    struct Priced
    {
        explicit Priced(QString alias = {})
            : table(QSqlBuilder::aliased(QStringLiteral("priced"), alias)) {}

        QSqlBuilder::TableRef table;
        QSqlBuilder::Column<double> price {table, "price"};
    };
    const Priced priced("p");
    compareStatement((priced.price == 5).build(), QStringLiteral("\"p\".\"price\" = ?"), {double(5)});
    compareStatement((2.5f <= priced.price).build(), QStringLiteral("\"p\".\"price\" >= ?"), {double(2.5)});
    compareStatement(priced.price.in({1, 2}).build(), QStringLiteral("\"p\".\"price\" IN (?, ?)"),
                     {double(1), double(2)});

    // the struct stands in for its table reference, and the result is what the dynamic form builds
    const auto joined = Selector(u, {u.id, u.name.as("user_name"), r.title})
                            .join(r, u.roleId == r.id)
                            .where(u.active == true && u.id > 100)
                            .build();
    const auto dynamic = Selector(u.table, {u.id, u.name.as("user_name"), r.title})
                             .join(r.table, u.roleId == r.id)
                             .where(u.active == true && OP::GT(u.table["id"], qlonglong(100)))
                             .build();
    compareStatement(joined, QStringLiteral(
        "SELECT \"u\".\"id\", \"u\".\"name\" AS \"user_name\", \"r\".\"title\" FROM \"users\" AS \"u\" "
        "INNER JOIN \"roles\" AS \"r\" ON \"u\".\"role_id\" = \"r\".\"id\" "
        "WHERE (\"u\".\"active\" = ?) AND (\"u\".\"id\" > ?);"), {true, qlonglong(100)});
    const auto* same = std::get_if<CompiledQuery>(&dynamic);
    QVERIFY(same);
    QCOMPARE(same->sql(), std::get<CompiledQuery>(joined).sql());
    QCOMPARE(same->bindings(), std::get<CompiledQuery>(joined).bindings());

    // another alias for the same table is another instance
    compareStatement(Selector(u, {u.id, manager.name.as("manager_name")})
                         .join(manager, u.roleId == manager.id, Join::LEFT)
                         .where(manager.id.isNull() || u.id.in({1, 2}))
                         .build(),
                     QStringLiteral("SELECT \"u\".\"id\", \"m\".\"name\" AS \"manager_name\" FROM \"users\" AS \"u\" "
                                    "LEFT JOIN \"users\" AS \"m\" ON \"u\".\"role_id\" = \"m\".\"id\" "
                                    "WHERE (\"m\".\"id\" IS NULL) OR (\"u\".\"id\" IN (?, ?));"),
                     {qlonglong(1), qlonglong(2)});

    // a declared table is a value: its columns keep their qualifier after a copy, a move
    // and a rebinding of the original
    Users original("u");
    auto copy = original;
    auto moved = std::move(copy);
    original = Users("x");
    compareStatement((moved.id == 1).build(), QStringLiteral("\"u\".\"id\" = ?"), {qlonglong(1)});
    compareStatement((original.id == 1).build(), QStringLiteral("\"x\".\"id\" = ?"), {qlonglong(1)});
    compareStatement(Selector(moved, {moved.id}).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\";"), {});

    // typed and dynamic references share one expression system; the OP helpers stay the
    // untyped way for a QVariant
    compareStatement((u.active == true && OP::IS_NULL(u.table["deleted_at"]) && OP::EQ(u.id, 7)).build(),
                     QStringLiteral("((\"u\".\"active\" = ?) AND (\"u\".\"deleted_at\" IS NULL)) AND (\"u\".\"id\" = ?)"),
                     {true, 7});
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_everyday_predicates()
{
    using namespace QSqlBuilder;
    using QSqlBuilderInternal::Rejected;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    // The rule behind like(): a text column alone, and a string for the pattern. The type of
    // the call is decided without instantiating either body: OP::Clause for an accepted call,
    // Rejected for a refused one
    static_assert(std::is_same_v<decltype(People("u").name.like("Alex%")), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.like(QString())), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.like(QLatin1String("Alex%"))), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").email.like("Alex%")), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").id.like("Alex%")), Rejected>);            // not a text column
    static_assert(std::is_same_v<decltype(People("u").active.like("Alex%")), Rejected>);
    static_assert(std::is_same_v<decltype(People("u").name.like(42)), Rejected>);                // not a string
    static_assert(std::is_same_v<decltype(People("u").name.like(QVariant())), Rejected>);        // QVariant is no value
    static_assert(std::is_same_v<decltype(People("u").name.like(nullptr)), Rejected>);

    // ...and behind between(): each bound by the value rules of the comparisons, on its own
    static_assert(std::is_same_v<decltype(People("u").age.between(18, 65)), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").age.between(uint(18), qlonglong{65})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.between("Ann", QString("Bob"))), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").active.between(false, true)), OP::Clause>);
    static_assert(std::is_same_v<decltype(Column<QDateTime>(TableRef("t"), "stamp").between(QDateTime(), QDateTime())),
                                 OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").age.between(2.5, 65)), Rejected>);         // the first bound
    static_assert(std::is_same_v<decltype(People("u").age.between(18, "65")), Rejected>);        // the second
    static_assert(std::is_same_v<decltype(People("u").age.between(QVariant(18), 65)), Rejected>);
    static_assert(std::is_same_v<decltype(People("u").name.between(18, 65)), Rejected>);
    static_assert(std::is_same_v<decltype(People("u").active.between(false, 1)), Rejected>);     // a bool column takes bool
    static_assert(std::is_same_v<decltype(Column<int>(TableRef("t"), "id").between(qlonglong{1}, 2)), Rejected>); // narrowing
    static_assert(std::is_same_v<decltype(Column<QDateTime>(TableRef("t"), "stamp").between(QDate(2026, 1, 1), QDateTime())),
                                 Rejected>);

    // notIn() takes the three list forms of in() and isNotNull() takes none; every one of them
    // is a clause
    static_assert(std::is_same_v<decltype(People("u").email.isNotNull()), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").roleId.notIn({1, 2, 3})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").roleId.notIn({})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").roleId.notIn(QList<qlonglong>())), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").active.notIn({true, false})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").active.notIn({})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.notIn({"Ann", "Bob"})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.notIn({QString("Ann"), QString("Bob")})), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.notIn(QList<QString>())), OP::Clause>);
    static_assert(std::is_same_v<decltype(People("u").name.notIn({})), OP::Clause>);

    const People u("u");
    const QString pattern = QStringLiteral("Alex%");

    // LIKE binds the pattern as the column's type
    compareStatement(u.name.like(pattern).build(), QStringLiteral("\"u\".\"name\" LIKE ?"), {pattern});
    compareStatement(u.name.like("Alex%").build(), QStringLiteral("\"u\".\"name\" LIKE ?"),
                     {QStringLiteral("Alex%")});
    compareStatement(u.email.like(QStringLiteral("o'brien%")).build(), QStringLiteral("\"u\".\"email\" LIKE ?"),
                     {QStringLiteral("o'brien%")});

    // BETWEEN binds both bounds as the column's type, in caller order, each widened or taken
    // as it is by the value rules
    compareStatement(u.age.between(18, 65).build(), QStringLiteral("\"u\".\"age\" BETWEEN ? AND ?"),
                     {qlonglong(18), qlonglong(65)});
    const uint low = 18;
    compareStatement(u.age.between(low, qlonglong(65)).build(), QStringLiteral("\"u\".\"age\" BETWEEN ? AND ?"),
                     {qlonglong(18), qlonglong(65)});
    compareStatement(u.name.between("Ann", QString("Bob")).build(),
                     QStringLiteral("\"u\".\"name\" BETWEEN ? AND ?"), {QStringLiteral("Ann"), QStringLiteral("Bob")});
    compareStatement(u.age.between(65, 18).build(), QStringLiteral("\"u\".\"age\" BETWEEN ? AND ?"),
                     {qlonglong(65), qlonglong(18)});

    // NOT IN is the negated IN of each list form; an empty list is true and binds nothing
    compareStatement(u.roleId.notIn({1, 2, 3}).build(), QStringLiteral("NOT (\"u\".\"role_id\" IN (?, ?, ?))"),
                     {qlonglong(1), qlonglong(2), qlonglong(3)});
    compareStatement(u.roleId.notIn(QList<qlonglong>{1, 2}).build(),
                     QStringLiteral("NOT (\"u\".\"role_id\" IN (?, ?))"), {qlonglong(1), qlonglong(2)});
    compareStatement(u.roleId.notIn(QList<qlonglong>()).build(), QStringLiteral("NOT (1 = 0)"), {});
    compareStatement(u.roleId.notIn({}).build(), QStringLiteral("NOT (1 = 0)"), {});
    compareStatement(u.active.notIn({true}).build(), QStringLiteral("NOT (\"u\".\"active\" IN (?))"), {true});
    compareStatement(u.active.notIn({}).build(), QStringLiteral("NOT (1 = 0)"), {});
    compareStatement(u.name.notIn({"Ann", "Bob"}).build(), QStringLiteral("NOT (\"u\".\"name\" IN (?, ?))"),
                     {QStringLiteral("Ann"), QStringLiteral("Bob")});
    compareStatement(u.name.notIn({QStringLiteral("Ann"), QString("Bob")}).build(),
                     QStringLiteral("NOT (\"u\".\"name\" IN (?, ?))"), {QStringLiteral("Ann"), QStringLiteral("Bob")});
    compareStatement(u.name.notIn(QList<QString>()).build(), QStringLiteral("NOT (1 = 0)"), {});
    compareStatement(u.name.notIn({}).build(), QStringLiteral("NOT (1 = 0)"), {});

    // IS NOT NULL is the negated IS NULL, qualified by the alias or by the table name
    compareStatement(u.email.isNotNull().build(), QStringLiteral("NOT (\"u\".\"email\" IS NULL)"), {});
    compareStatement(People().email.isNotNull().build(), QStringLiteral("NOT (\"people\".\"email\" IS NULL)"), {});

    // ! negates LIKE and BETWEEN the same way, and the four nest with everything else
    compareStatement((!u.name.like(pattern)).build(), QStringLiteral("NOT (\"u\".\"name\" LIKE ?)"), {pattern});
    compareStatement((!u.age.between(18, 65)).build(), QStringLiteral("NOT (\"u\".\"age\" BETWEEN ? AND ?)"),
                     {qlonglong(18), qlonglong(65)});
    const auto filter = u.name.like(pattern) && u.age.between(18, 65) && u.roleId.notIn({1, 2, 3}) && u.email.isNotNull();
    const QVariantList filterBindings{pattern, qlonglong(18), qlonglong(65), qlonglong(1), qlonglong(2), qlonglong(3)};
    compareStatement(filter.build(), QStringLiteral(
        "(((\"u\".\"name\" LIKE ?) AND (\"u\".\"age\" BETWEEN ? AND ?)) AND (NOT (\"u\".\"role_id\" IN (?, ?, ?)))) "
        "AND (NOT (\"u\".\"email\" IS NULL))"), filterBindings);
    compareStatement((u.id > 100 || filter).build(), QStringLiteral(
        "(\"u\".\"id\" > ?) OR ((((\"u\".\"name\" LIKE ?) AND (\"u\".\"age\" BETWEEN ? AND ?)) "
        "AND (NOT (\"u\".\"role_id\" IN (?, ?, ?)))) AND (NOT (\"u\".\"email\" IS NULL)))"),
        QVariantList{qlonglong(100)} << filterBindings);

    // through the SELECT, each dialect quoting the references its way: the predicate on
    // SQLite by its strict quotes, which is where an unknown name would pass for a string
    const auto select = Selector(u, {u.id}).where(filter);
    compareStatement(select.build(), QStringLiteral(
        "SELECT \"u\".\"id\" FROM \"people\" AS \"u\" WHERE (((\"u\".\"name\" LIKE ?) AND (\"u\".\"age\" BETWEEN ? AND ?)) "
        "AND (NOT (\"u\".\"role_id\" IN (?, ?, ?)))) AND (NOT (\"u\".\"email\" IS NULL));"), filterBindings);
    compareStatement(select.build(Dialect::PostgreSQL), QStringLiteral(
        "SELECT \"u\".\"id\" FROM \"people\" AS \"u\" WHERE (((\"u\".\"name\" LIKE ?) AND (\"u\".\"age\" BETWEEN ? AND ?)) "
        "AND (NOT (\"u\".\"role_id\" IN (?, ?, ?)))) AND (NOT (\"u\".\"email\" IS NULL));"), filterBindings);
    compareStatement(select.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"u\".\"id\" FROM \"people\" AS \"u\" WHERE (((`u`.`name` LIKE ?) AND (`u`.`age` BETWEEN ? AND ?)) "
        "AND (NOT (`u`.`role_id` IN (?, ?, ?)))) AND (NOT (`u`.`email` IS NULL));"), filterBindings);
    compareStatement(select.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [u].[id] FROM [people] AS [u] WHERE ((([u].[name] LIKE ?) AND ([u].[age] BETWEEN ? AND ?)) "
        "AND (NOT ([u].[role_id] IN (?, ?, ?)))) AND (NOT ([u].[email] IS NULL));"), filterBindings);

    // through the writes: SET binds before the WHERE, a two-bound predicate included
    const People p;
    compareStatement(Updater(p).set(p.age, 30).where(p.age.between(18, 65)).build(), QStringLiteral(
        "UPDATE \"people\" SET \"age\" = ? WHERE \"people\".\"age\" BETWEEN ? AND ?;"),
        {qlonglong(30), qlonglong(18), qlonglong(65)});
    compareStatement(Updater(p).set(p.age, 30).where(p.age.between(18, 65)).build(Dialect::SqlServer), QStringLiteral(
        "UPDATE [people] SET [age] = ? WHERE [people].[age] BETWEEN ? AND ?;"),
        {qlonglong(30), qlonglong(18), qlonglong(65)});
    compareStatement(Deleter(p).where(p.name.like(pattern) && p.roleId.notIn({1})).build(Dialect::SQLite),
                     QStringLiteral("DELETE FROM \"people\" WHERE (`people`.`name` LIKE ?) AND (NOT (`people`.`role_id` IN (?)));"),
                     {pattern, qlonglong(1)});
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_order_group_distinct()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const Users u("u");
    const Users manager("m");
    const Users plain;

    // The example of the issue: grouping and sorting by declared columns, each call appending
    // its term with its own direction, on the three dialects, and no binding from either
    auto grouped = Selector(u, {u.roleId, u.active, RawSql("COUNT(*)").as("total")})
                       .groupBy(u.roleId)
                       .groupBy(u.active)
                       .orderBy(u.roleId, Order::ASC)
                       .orderBy(u.active, Order::DESC);
    const QString groupedSql = QStringLiteral(
        "SELECT \"u\".\"role_id\", \"u\".\"active\", COUNT(*) AS \"total\" FROM \"users\" AS \"u\" "
        "GROUP BY \"u\".\"role_id\", \"u\".\"active\" ORDER BY \"u\".\"role_id\" ASC, \"u\".\"active\" DESC;");
    compareStatement(grouped.build(), groupedSql, {});
    compareStatement(grouped.build(Dialect::PostgreSQL), groupedSql, {});
    compareStatement(grouped.build(Dialect::SQLite), groupedSql, {});
    compareStatement(grouped.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [u].[role_id], [u].[active], COUNT(*) AS [total] FROM [users] AS [u] "
        "GROUP BY [u].[role_id], [u].[active] ORDER BY [u].[role_id] ASC, [u].[active] DESC;"), {});

    // DISTINCT over the same projection; a second call changes nothing
    compareStatement(Selector(u, {u.roleId}).distinct().build(),
                     QStringLiteral("SELECT DISTINCT \"u\".\"role_id\" FROM \"users\" AS \"u\";"), {});
    compareStatement(Selector(u, {u.roleId}).distinct().distinct().orderBy(u.roleId, Order::DESC).build(),
                     QStringLiteral("SELECT DISTINCT \"u\".\"role_id\" FROM \"users\" AS \"u\" ORDER BY \"u\".\"role_id\" DESC;"),
                     {});
    compareStatement(Selector(u, {u.roleId}).distinct().build(Dialect::SqlServer),
                     QStringLiteral("SELECT DISTINCT [u].[role_id] FROM [users] AS [u];"), {});

    // Mixed terms: a name, a trusted expression, a dynamic reference and a declared one, each
    // sort keeping its own direction; a reference without an alias is qualified by the table
    // name. A string is one identifier, so the dot of "u.role_id" belongs to that column's own
    // name; the alias of a projection is an expression, and goes in as RawSql
    compareStatement(Selector(u, {u.id})
                         .groupBy(QStringLiteral("u.role_id"))
                         .groupBy(u.active)
                         .groupBy(u.table["id"])
                         .orderBy(RawSql(QStringLiteral("total")), Order::DESC)
                         .orderBy(u.id, Order::ASC)
                         .orderBy(u.table["name"], Order::DESC)
                         .build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" "
                                    "GROUP BY \"u\".\"u.role_id\", \"u\".\"active\", \"u\".\"id\" "
                                    "ORDER BY total DESC, \"u\".\"id\" ASC, \"u\".\"name\" DESC;"),
                     {});
    compareStatement(Selector(plain, {plain.id}).groupBy(plain.roleId).orderBy(plain.name, Order::ASC).build(),
                     QStringLiteral("SELECT \"users\".\"id\" FROM \"users\" GROUP BY \"users\".\"role_id\" "
                                    "ORDER BY \"users\".\"name\" ASC;"),
                     {});

    // Two aliases of one table: each reference keeps its own
    compareStatement(Selector(u, {u.id, manager.name})
                         .join(manager, u.roleId == manager.id)
                         .groupBy(manager.name)
                         .groupBy(u.id)
                         .orderBy(manager.name, Order::ASC)
                         .orderBy(u.id, Order::DESC)
                         .build(),
                     QStringLiteral("SELECT \"u\".\"id\", \"m\".\"name\" FROM \"users\" AS \"u\" "
                                    "INNER JOIN \"users\" AS \"m\" ON \"u\".\"role_id\" = \"m\".\"id\" "
                                    "GROUP BY \"m\".\"name\", \"u\".\"id\" ORDER BY \"m\".\"name\" ASC, \"u\".\"id\" DESC;"),
                     {});

    // A bare reference is qualified when nothing is joined, as a projection is, and left to
    // the database otherwise
    compareStatement(Selector(u, {u.id}).groupBy(ColumnRef("role_id")).orderBy(ColumnRef("name"), Order::ASC).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\" "
                                    "ORDER BY \"u\".\"name\" ASC;"),
                     {});
    compareStatement(Selector(u, {u.id})
                         .join(manager, u.roleId == manager.id)
                         .groupBy(ColumnRef("role_id"))
                         .orderBy(ColumnRef("id"), Order::ASC)
                         .build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" "
                                    "INNER JOIN \"users\" AS \"m\" ON \"u\".\"role_id\" = \"m\".\"id\" "
                                    "GROUP BY \"role_id\" ORDER BY \"id\" ASC;"),
                     {});

    // Quoted components, each on its own
    const auto odd = TableRef::qualified({"app", "us\"ers"}).as("u");
    compareStatement(Selector(odd, {odd["id"]}).groupBy(odd["or\"der"]).orderBy(odd["na.me"], Order::DESC).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"app\".\"us\"\"ers\" AS \"u\" "
                                    "GROUP BY \"u\".\"or\"\"der\" ORDER BY \"u\".\"na.me\" DESC;"),
                     {});
    compareStatement(Selector(odd, {odd["id"]}).groupBy(odd["or\"der"]).orderBy(odd["na.me"], Order::DESC)
                         .build(Dialect::SqlServer),
                     QStringLiteral("SELECT [u].[id] FROM [app].[us\"ers] AS [u] "
                                    "GROUP BY [u].[or\"der] ORDER BY [u].[na.me] DESC;"),
                     {});

    // WHERE and HAVING keep their bindings and their rendering, the predicate on SQLite by the
    // strict quotes and the terms by the ordinary ones; the terms bind nothing, before or after
    const QString pattern = QStringLiteral("A%");
    const QVariantList bindings{qlonglong(5), pattern, 1};
    const auto filtered = Selector(u, {u.roleId})
                              .where(u.id > 5 && u.name.like(pattern))
                              .groupBy(u.roleId)
                              .having(OP::GT(u.table["role_id"], 1))
                              .orderBy(u.roleId, Order::ASC);
    compareStatement(filtered.build(), QStringLiteral(
        "SELECT \"u\".\"role_id\" FROM \"users\" AS \"u\" WHERE (\"u\".\"id\" > ?) AND (\"u\".\"name\" LIKE ?) "
        "GROUP BY \"u\".\"role_id\" HAVING \"u\".\"role_id\" > ? ORDER BY \"u\".\"role_id\" ASC;"), bindings);
    compareStatement(filtered.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"u\".\"role_id\" FROM \"users\" AS \"u\" WHERE (`u`.`id` > ?) AND (`u`.`name` LIKE ?) "
        "GROUP BY \"u\".\"role_id\" HAVING `u`.`role_id` > ? ORDER BY \"u\".\"role_id\" ASC;"), bindings);
    compareStatement(filtered.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [u].[role_id] FROM [users] AS [u] WHERE ([u].[id] > ?) AND ([u].[name] LIKE ?) "
        "GROUP BY [u].[role_id] HAVING [u].[role_id] > ? ORDER BY [u].[role_id] ASC;"), bindings);

    // Pagination after the terms: SQL Server needs a sort order, and binds the page's values alone
    compareStatement(Selector(u, {u.id}).orderBy(u.id, Order::ASC).limit(9).offset(7).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" ORDER BY \"u\".\"id\" ASC LIMIT ? OFFSET ?;"),
                     {9, 7});
    compareStatement(Selector(u, {u.id}).distinct().orderBy(u.id, Order::ASC).offset(3).limit(4)
                         .build(Dialect::SqlServer),
                     QStringLiteral("SELECT DISTINCT [u].[id] FROM [users] AS [u] ORDER BY [u].[id] ASC "
                                    "OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;"),
                     {3, 4});

    // What the build refuses
    const auto refusal = [](const QSqlBuilder::CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<QSqlBuilder::CompileError>(&result);
        return error && error->message.contains(expected);
    };
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
    {
        QVERIFY2(refusal(Selector(u, {u.id}).orderBy(u.id, Order::ASC).orderBy("   ", Order::DESC).build(dialect),
                         QStringLiteral("identifier")),
                 "a blank sort name after a good one compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).orderBy(u.id, Order::ASC).orderBy(RawSql(" "), Order::DESC).build(dialect),
                         QStringLiteral("RawSql")),
                 "a blank sort expression after a good one compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).groupBy(u.roleId).groupBy(QString()).build(dialect),
                         QStringLiteral("identifier")),
                 "a blank group name after a good one compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).groupBy(u.roleId).groupBy(RawSql(" ")).build(dialect),
                         QStringLiteral("RawSql")),
                 "a blank group expression after a good one compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).groupBy(ColumnRef("")).build(dialect), QStringLiteral("identifier")),
                 "a blank group reference compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).orderBy(ColumnRef(" "), Order::ASC).build(dialect),
                         QStringLiteral("identifier")),
                 "a blank sort reference compiled");
    }
    QVERIFY2(refusal(Selector(u, {u.id}).distinct().offset(3).build(Dialect::SqlServer), QStringLiteral("orderBy()")),
             "a DISTINCT page without a sort order compiled for SQL Server");
    QVERIFY2(refusal(Selector(u, {u.id}).groupBy(u.roleId).limit(9).build(Dialect::SqlServer), QStringLiteral("orderBy()")),
             "a grouped page without a sort order compiled for SQL Server");
    QVERIFY(std::holds_alternative<CompiledQuery>(Selector(u, {u.id}).groupBy(u.roleId).limit(9).build()));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_aggregates()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const Users u("u");
    const Users manager("m");
    const Users plain;

    // The example of the issue: COUNT(*) and the functions over declared columns, the references
    // as the projection renders them; a composed having(); an aggregate as an ORDER BY term. The
    // WHERE bindings first, then the HAVING ones, and none from an aggregate
    auto grouped = Selector(u, {u.roleId, COUNT().as("users"), COUNT_DISTINCT(u.roleId).as("distinct"), AVG(u.id).as("mean")})
                       .where(u.active == true)
                       .groupBy(u.roleId)
                       .having(COUNT() >= 5 && AVG(u.id) > 100)
                       .orderBy(AVG(u.id), Order::DESC);
    const QString postgres = QStringLiteral(
        "SELECT \"u\".\"role_id\", COUNT(*) AS \"users\", COUNT(DISTINCT \"u\".\"role_id\") AS \"distinct\", "
        "AVG(\"u\".\"id\") AS \"mean\" FROM \"users\" AS \"u\" WHERE \"u\".\"active\" = ? "
        "GROUP BY \"u\".\"role_id\" HAVING (COUNT(*) >= ?) AND (AVG(\"u\".\"id\") > ?) ORDER BY AVG(\"u\".\"id\") DESC;");
    compareStatement(grouped.build(), postgres, {true, 5, 100});
    compareStatement(grouped.build(Dialect::PostgreSQL), postgres, {true, 5, 100});
    // the predicate by the strict quotes of SQLite, the terms and the projection by the ordinary ones
    compareStatement(grouped.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"u\".\"role_id\", COUNT(*) AS \"users\", COUNT(DISTINCT \"u\".\"role_id\") AS \"distinct\", "
        "AVG(\"u\".\"id\") AS \"mean\" FROM \"users\" AS \"u\" WHERE `u`.`active` = ? "
        "GROUP BY \"u\".\"role_id\" HAVING (COUNT(*) >= ?) AND (AVG(`u`.`id`) > ?) ORDER BY AVG(\"u\".\"id\") DESC;"),
        {true, 5, 100});
    compareStatement(grouped.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [u].[role_id], COUNT(*) AS [users], COUNT(DISTINCT [u].[role_id]) AS [distinct], "
        "AVG([u].[id]) AS [mean] FROM [users] AS [u] WHERE [u].[active] = ? "
        "GROUP BY [u].[role_id] HAVING (COUNT(*) >= ?) AND (AVG([u].[id]) > ?) ORDER BY AVG([u].[id]) DESC;"),
        {true, 5, 100});

    // Every function over a dynamic reference and over a bare one, which the projection qualifies
    compareStatement(Selector(u, {COUNT(u.table["id"]), SUM(u.table["id"]), MIN(u.table["id"]), MAX(u.table["id"]),
                                  AVG(ColumnRef("id"))})
                         .build(),
                     QStringLiteral("SELECT COUNT(\"u\".\"id\"), SUM(\"u\".\"id\"), MIN(\"u\".\"id\"), MAX(\"u\".\"id\"), "
                                    "AVG(\"u\".\"id\") FROM \"users\" AS \"u\";"),
                     {});
    // ...and a bare one in a predicate stays bare, as every reference of a predicate does
    compareStatement(Selector(u, {u.id}).groupBy(u.roleId).having(COUNT(ColumnRef("role_id")) == 1).build(Dialect::SQLite),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\" "
                                    "HAVING COUNT(`role_id`) = ?;"),
                     {1});

    // Each comparison with the bound value on the right, as given: an int, a double, a QString
    compareStatement(Selector(u, {u.id}).groupBy(u.roleId).having(COUNT() == 1 && MIN(u.id) < 3 && MAX(u.id) > 5).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\" "
                                    "HAVING ((COUNT(*) = ?) AND (MIN(\"u\".\"id\") < ?)) AND (MAX(\"u\".\"id\") > ?);"),
                     {1, 3, 5});
    compareStatement(Selector(u, {u.id}).groupBy(u.roleId)
                          .having(COUNT(u.id) != 2 || (MIN(u.id) <= 4 && MAX(u.id) >= 6))
                          .build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\" "
                                    "HAVING (COUNT(\"u\".\"id\") != ?) OR ((MIN(\"u\".\"id\") <= ?) AND (MAX(\"u\".\"id\") >= ?));"),
                     {2, 4, 6});
    compareStatement(Selector(u, {u.id}).groupBy(u.roleId).having(AVG(u.id) > 2.5 && MIN(u.name) == QStringLiteral("Ann")).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\" "
                                    "HAVING (AVG(\"u\".\"id\") > ?) AND (MIN(\"u\".\"name\") = ?);"),
                     {2.5, QStringLiteral("Ann")});

    // Mixed ordering with the terms of #46; two aliases of one table; COUNT(DISTINCT) beside
    // SELECT DISTINCT, each its own keyword; and the SQL Server page after an aggregate term
    compareStatement(Selector(u, {u.roleId})
                         .groupBy(u.roleId)
                         .orderBy(AVG(u.id), Order::DESC)
                         .orderBy(u.roleId, Order::ASC)
                         .orderBy(QStringLiteral("x"), Order::ASC)
                         .build(),
                     QStringLiteral("SELECT \"u\".\"role_id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\" "
                                    "ORDER BY AVG(\"u\".\"id\") DESC, \"u\".\"role_id\" ASC, \"u\".\"x\" ASC;"),
                     {});
    compareStatement(Selector(u, {u.id, manager.name})
                         .join(manager, u.roleId == manager.id)
                         .groupBy(manager.name)
                         .having(COUNT(manager.id) >= 1)
                         .orderBy(AVG(manager.id), Order::ASC)
                         .build(),
                     QStringLiteral("SELECT \"u\".\"id\", \"m\".\"name\" FROM \"users\" AS \"u\" "
                                    "INNER JOIN \"users\" AS \"m\" ON \"u\".\"role_id\" = \"m\".\"id\" "
                                    "GROUP BY \"m\".\"name\" HAVING COUNT(\"m\".\"id\") >= ? ORDER BY AVG(\"m\".\"id\") ASC;"),
                     {1});
    const auto odd = TableRef::qualified({"app", "us\"ers"}).as("u");
    compareStatement(Selector(odd, {SUM(odd["sa\"lary"]).as("pay")}).groupBy(odd["sa\"lary"]).build(Dialect::SqlServer),
                     QStringLiteral("SELECT SUM([u].[sa\"lary]) AS [pay] FROM [app].[us\"ers] AS [u] "
                                    "GROUP BY [u].[sa\"lary];"),
                     {});
    compareStatement(Selector(u, {u.roleId, COUNT_DISTINCT(u.id).as("n")}).distinct().groupBy(u.roleId).build(),
                     QStringLiteral("SELECT DISTINCT \"u\".\"role_id\", COUNT(DISTINCT \"u\".\"id\") AS \"n\" "
                                    "FROM \"users\" AS \"u\" GROUP BY \"u\".\"role_id\";"),
                     {});
    compareStatement(Selector(u, {u.roleId})
                         .groupBy(u.roleId)
                         .orderBy(COUNT(), Order::ASC)
                         .offset(3)
                         .limit(4)
                         .build(Dialect::SqlServer),
                     QStringLiteral("SELECT [u].[role_id] FROM [users] AS [u] GROUP BY [u].[role_id] "
                                    "ORDER BY COUNT(*) ASC OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;"),
                     {3, 4});

    // Without an alias the driver names the column, so the same function twice is no duplicate
    // at build time; two aliases are, by the check of every projection
    QVERIFY(std::holds_alternative<CompiledQuery>(Selector(u, {COUNT(), COUNT(u.id)}).build()));
    const auto refusal = [](const QSqlBuilder::CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<QSqlBuilder::CompileError>(&result);
        return error && error->message.contains(expected);
    };
    QVERIFY2(refusal(Selector(u, {COUNT().as("n"), COUNT(u.id).as("n")}).build(),
                     QStringLiteral("Duplicate SELECT result name: n")),
             "two projections of aggregates under one alias compiled");

    // An aggregate predicate is for having(): a WHERE, an ON predicate, an UPDATE and a DELETE
    // refuse it at build time, nested under AND, OR and NOT alike; trusted SQL is not parsed
    const auto inWhere = COUNT() > 1;
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
    {
        QVERIFY2(refusal(Selector(u, {u.id}).where(inWhere).build(dialect), QStringLiteral("belongs in having()")),
                 "an aggregate in WHERE compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).where(u.active == true && (inWhere || !(AVG(u.id) <= 2))).build(dialect),
                         QStringLiteral("the WHERE predicate takes none")),
                 "a nested aggregate in WHERE compiled");
        QVERIFY2(refusal(Selector(u, {u.id}).join(manager, manager.roleId == u.roleId && MAX(manager.id) > 1).build(dialect),
                         QStringLiteral("a JOIN ON predicate takes none")),
                 "an aggregate in an ON predicate compiled");
        QVERIFY2(refusal(Updater(plain).set(plain.name, "x").where(plain.id == 1 && inWhere).build(dialect),
                         QStringLiteral("an UPDATE takes none")),
                 "an aggregate in the WHERE of an UPDATE compiled");
        QVERIFY2(refusal(Deleter(plain).where(COUNT() > 1).build(dialect), QStringLiteral("a DELETE takes none")),
                 "an aggregate in the WHERE of a DELETE compiled");
    }
    // ...and having() takes the same clauses, and where() takes the predicate around a trusted one
    QVERIFY(std::holds_alternative<CompiledQuery>(Selector(u, {u.id}).groupBy(u.roleId).having(inWhere).build()));
    QVERIFY(std::holds_alternative<CompiledQuery>(Selector(u, {u.id}).join(manager, manager.roleId == u.roleId).build()));
    QVERIFY(std::holds_alternative<CompiledQuery>(
        Selector(u, {u.id}).where(OP::Clause::trustedSql(QStringLiteral("COUNT(*) > 1"))).build()));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_typed_writes()
{
    using namespace QSqlBuilder;
    using QSqlBuilderInternal::Rejected;
    using QSqlBuilderInternal::Type;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    // The value rules of the comparisons, now on assignment: exact, widened, a literal
    // and the typed NULL are taken...
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<qlonglong>, int>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<bool>, bool>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<QString>, const char*>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<double>, float>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<qlonglong>, SqlNull>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<QDateTime>, SqlNull>, Updater>);
    // ...and a value of another type is refused by name, QVariant included, as in a comparison
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<bool>, int>, Rejected>);   // set(u.active, 1)
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<QString>, int>, Rejected>); // set(u.name, 42)
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<qlonglong>, QVariant>, Rejected>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<qlonglong>, double>, Rejected>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<QString>, std::nullptr_t>, Rejected>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, Column<qlonglong>, Column<qlonglong>>, Rejected>);
    // A plain reference stays dynamic, any QVariant, and never takes over a typed column.
    // sqlNull has no type to take from it, no column is no assignment, and like the other
    // builder calls set() needs an rvalue.
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, ColumnRef, QVariant>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, ColumnRef, int>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, ColumnRef, SqlNull>, Rejected>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, QString, QVariant>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<Assigns, QString, SqlNull>, Rejected>);
    static_assert(!std::is_invocable_v<AssignsInPlace, Column<bool>, bool>);

    // sqlNull takes the column's type on either Qt: a null QVariant of exactly that type,
    // for every type a column may have, never an untyped invalid one
    const auto nullIsTyped = [](auto type) {
        using T = decltype(typeOf(type));
        const QVariant null = QSqlBuilderInternal::AssignmentBinding<Column<T>>::bind(SqlNull{});
        return null.isValid() && null.isNull() && null.userType() == QVariant::fromValue(T{}).userType();
    };
    QVERIFY(nullIsTyped(Type<bool>{}));
    QVERIFY(nullIsTyped(Type<int>{}));
    QVERIFY(nullIsTyped(Type<uint>{}));
    QVERIFY(nullIsTyped(Type<qlonglong>{}));
    QVERIFY(nullIsTyped(Type<qulonglong>{}));
    QVERIFY(nullIsTyped(Type<double>{}));
    QVERIFY(nullIsTyped(Type<QString>{}));
    QVERIFY(nullIsTyped(Type<QByteArray>{}));
    QVERIFY(nullIsTyped(Type<QDate>{}));
    QVERIFY(nullIsTyped(Type<QTime>{}));
    QVERIFY(nullIsTyped(Type<QDateTime>{}));

    const Users u;
    const Users other("o");
    const auto nullRole = QSqlBuilderInternal::AssignmentBinding<Column<qlonglong>>::bind(SqlNull{});

    // SET in call order, which is not alphabetical here: name, active, role_id. The NULL
    // is the column's type and the integers are widened to it; SET binds before WHERE
    auto update = Updater(u).set(u.name, "Alice").set(u.active, true).set(u.roleId, sqlNull)
                      .where(u.id == 42 || u.roleId > 5);
    const QVariantList updateBindings{QStringLiteral("Alice"), true, nullRole,
                                      QVariant::fromValue(qlonglong{42}), QVariant::fromValue(qlonglong{5})};
    compareStatement(update.build(), QStringLiteral(
        "UPDATE \"users\" SET \"name\" = ?, \"active\" = ?, \"role_id\" = ? "
        "WHERE (\"users\".\"id\" = ?) OR (\"users\".\"role_id\" > ?);"), updateBindings);
    compareStatement(update.build(QSqlBuilder::Dialect::PostgreSQL), QStringLiteral(
        "UPDATE \"users\" SET \"name\" = ?, \"active\" = ?, \"role_id\" = ? "
        "WHERE (\"users\".\"id\" = ?) OR (\"users\".\"role_id\" > ?);"), updateBindings);
    compareStatement(update.build(QSqlBuilder::Dialect::SQLite), QStringLiteral(
        "UPDATE \"users\" SET \"name\" = ?, \"active\" = ?, \"role_id\" = ? "
        "WHERE (`users`.`id` = ?) OR (`users`.`role_id` > ?);"), updateBindings);
    compareStatement(update.build(QSqlBuilder::Dialect::SqlServer), QStringLiteral(
        "UPDATE [users] SET [name] = ?, [active] = ?, [role_id] = ? "
        "WHERE ([users].[id] = ?) OR ([users].[role_id] > ?);"), updateBindings);
    compareStatement(Updater(u).set(u.active, false).allRows().build(),
                     QStringLiteral("UPDATE \"users\" SET \"active\" = ?;"), {false});

    auto remove = Deleter(u).where(u.id == 42);
    const QVariantList idBinding{QVariant::fromValue(qlonglong{42})};
    compareStatement(remove.build(), QStringLiteral("DELETE FROM \"users\" WHERE \"users\".\"id\" = ?;"), idBinding);
    compareStatement(remove.build(QSqlBuilder::Dialect::SQLite),
                     QStringLiteral("DELETE FROM \"users\" WHERE `users`.`id` = ?;"), idBinding);
    compareStatement(remove.build(QSqlBuilder::Dialect::SqlServer),
                     QStringLiteral("DELETE FROM [users] WHERE [users].[id] = ?;"), idBinding);
    compareStatement(Deleter(u).allRows().build(), QStringLiteral("DELETE FROM \"users\";"), {});
    compareStatement(Deleter(u).allRows().build(QSqlBuilder::Dialect::SqlServer),
                     QStringLiteral("DELETE FROM [users];"), {});

    // Each identifier component is quoted on its own, in the target as in the assignment
    const auto app = TableRef::qualified({"app", "us\"ers"});
    compareStatement(Updater(app).set(app["na.me"], QStringLiteral("x")).allRows().build(),
                     QStringLiteral("UPDATE \"app\".\"us\"\"ers\" SET \"na.me\" = ?;"), {QStringLiteral("x")});
    compareStatement(Deleter(app).allRows().build(QSqlBuilder::Dialect::SqlServer),
                     QStringLiteral("DELETE FROM [app].[us\"ers];"), {});

    // The dynamic form: a plain reference takes any QVariant, a bare name is the
    // database's to resolve, and a typed column goes dynamic through an explicit ColumnRef
    const QVariant role = QVariant::fromValue(qlonglong{7});
    compareStatement(Updater(u).set(u.table["role_id"], role).set(ColumnRef("name"), QStringLiteral("Ann")).allRows().build(),
                     QStringLiteral("UPDATE \"users\" SET \"role_id\" = ?, \"name\" = ?;"), {role, QStringLiteral("Ann")});
    compareStatement(Updater(u).set(ColumnRef(u.active), QVariant(true)).where(u.id == 1).build(),
                     QStringLiteral("UPDATE \"users\" SET \"active\" = ? WHERE \"users\".\"id\" = ?;"),
                     {QVariant(true), QVariant::fromValue(qlonglong{1})});

    // What a build refuses
    const auto refusal = [](const QSqlBuilder::CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<QSqlBuilder::CompileError>(&result);
        return error && error->message.contains(expected);
    };
    // an aliased target, on every dialect
    for (QSqlBuilder::Dialect dialect : {QSqlBuilder::Dialect::PostgreSQL, QSqlBuilder::Dialect::SQLite,
                                         QSqlBuilder::Dialect::SqlServer})
    {
        QVERIFY2(refusal(Updater(Users("u")).set(u.name, "x").where(u.id == 1).build(dialect), QStringLiteral("aliased")),
                 "an aliased UPDATE target compiled");
        QVERIFY2(refusal(Deleter(Users("u")).where(u.id == 1).build(dialect), QStringLiteral("aliased")),
                 "an aliased DELETE target with a predicate compiled");
        QVERIFY2(refusal(Deleter(Users("u")).allRows().build(dialect), QStringLiteral("aliased")),
                 "an aliased DELETE target with allRows() compiled");
    }
    // an assignment from another table reference, a duplicate, nothing to set, no predicate
    QVERIFY2(refusal(Updater(u).set(other.name, "x").where(u.id == 1).build(), QStringLiteral("o.name")),
             "a column of another table reference compiled into SET");
    QVERIFY2(refusal(Updater(u).set(u.name, "a").set(u.name, "b").where(u.id == 1).build(),
                     QStringLiteral("Duplicate SET column: name")),
             "the same column assigned twice compiled");
    QVERIFY2(refusal(Updater(u).set(u.name, "a").set(ColumnRef("name"), "b").where(u.id == 1).build(),
                     QStringLiteral("Duplicate SET column: name")),
             "a bare name assigned over a qualified one compiled");
    QVERIFY2(refusal(Updater(u).where(u.id == 1).build(), QStringLiteral("at least one set()")),
             "an UPDATE without assignments compiled");
    QVERIFY2(refusal(Updater(u).set(u.name, "a").build(), QStringLiteral("without where()")),
             "an UPDATE without a predicate compiled");
    QVERIFY2(refusal(Deleter(u).build(), QStringLiteral("without where()")),
             "a DELETE without a predicate compiled");
    QVERIFY2(refusal(Deleter(TableRef("")).allRows().build(), QStringLiteral("nonempty")),
             "a blank table name compiled");

    // An alias that spells the target's own name is another reference all the same: a
    // column keeps where it came from, typed or dynamic, while SELECT keeps rendering
    // the alias and a bare reference keeps writing
    const auto disguised = TableRef("roles").as("users");
    QVERIFY2(refusal(Updater(u).set(disguised["name"], "x").allRows().build(), QStringLiteral("users.name")),
             "a dynamic column of an aliased reference spelled like the target compiled into SET");
    QVERIFY2(refusal(Updater(u).set(Roles("users").title, "x").allRows().build(), QStringLiteral("users.title")),
             "a typed column of an aliased reference spelled like the target compiled into SET");
    compareStatement(Selector(disguised, {disguised["name"]}).build(),
                     QStringLiteral("SELECT \"users\".\"name\" FROM \"roles\" AS \"users\";"), {});
    compareStatement(Updater(u).set(ColumnRef("name"), "x").allRows().build(),
                     QStringLiteral("UPDATE \"users\" SET \"name\" = ?;"), {QStringLiteral("x")});

    // One column assigned twice: SQLite folds ASCII case, so NAME is name there, and no
    // further than ASCII; the quoted names stay distinct on PostgreSQL, and whether they
    // do on SQL Server is the collation's, which is not guessed
    const QVariantList both{QStringLiteral("first"), QStringLiteral("second")};
    const auto twice = Updater(u).set(u.table["name"], "first").set(u.table["NAME"], "second").allRows();
    QVERIFY2(refusal(twice.build(QSqlBuilder::Dialect::SQLite), QStringLiteral("Duplicate SET column: NAME")),
             "name and NAME compiled as two columns for SQLite");
    compareStatement(twice.build(), QStringLiteral("UPDATE \"users\" SET \"name\" = ?, \"NAME\" = ?;"), both);
    compareStatement(twice.build(QSqlBuilder::Dialect::SqlServer),
                     QStringLiteral("UPDATE [users] SET [name] = ?, [NAME] = ?;"), both);
    // The folding stops at ASCII: the Cyrillic names below differ in their first letter
    // alone and are two columns on SQLite too. Built from code points, as literals lose
    // them where the compiler's code page has no Cyrillic
    const QString lowerName = QString(QChar(0x0438)) + QChar(0x043C) + QChar(0x044F);
    const QString upperName = QString(QChar(0x0418)) + QChar(0x043C) + QChar(0x044F);
    compareStatement(Updater(u).set(u.table[lowerName], "first").set(u.table[upperName], "second").allRows()
                         .build(QSqlBuilder::Dialect::SQLite),
                     QStringLiteral("UPDATE \"users\" SET \"") + lowerName + "\" = ?, \"" + upperName + "\" = ?;", both);
    QVERIFY2(refusal(Updater(u).set(u.name, "a").set(ColumnRef("NAME"), "b").where(u.id == 1)
                          .build(QSqlBuilder::Dialect::SQLite),
                     QStringLiteral("Duplicate SET column: NAME")),
             "a bare NAME over a qualified name compiled for SQLite");
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_joins()
{
    using namespace QSqlBuilder;
    using StructuredJoin = Selector (Selector::*)(TableRef, OP::Clause, Join) &&;
    static_assert(!std::is_invocable_v<decltype(static_cast<StructuredJoin>(&Selector::join)),
                                      Selector&, TableRef, OP::Clause, Join>);
    static_assert(!std::is_invocable_v<decltype(&Selector::crossJoin), Selector&, TableRef>);

    const auto users = TableRef::qualified({"app", "users"}).as("u");
    const auto roles = TableRef("roles").as("r");
    const auto teams = TableRef("teams").as("t");
    const auto dates = TableRef("dates").as("d");
    const QString roleName = QStringLiteral("t.id ?");
    const auto teamSize = QVariant::fromValue(qlonglong{5000000000});

    auto query = Selector(users, {users["id"].as("user_id"), roles["id"].as("role_id")})
        .where(users["active"] == true);
    query = std::move(query).join(roles, (users["role_id"] == roles["id"]) && (roles["name"] == roleName))
        .join(teams, (roles["team_id"] == teams["id"]) && OP::GE(teams["size"], teamSize), Join::LEFT)
        .crossJoin(dates)
        .groupBy(users["id"])
        .groupBy(roles["id"])
        .having(roles["id"] == -1)
        .having(OP::GT(roles["id"], 4))
        .limit(10);

    compareStatement(query.build(), QStringLiteral(
        "SELECT \"u\".\"id\" AS \"user_id\", \"r\".\"id\" AS \"role_id\" FROM \"app\".\"users\" AS \"u\" "
        "INNER JOIN \"roles\" AS \"r\" ON (\"u\".\"role_id\" = \"r\".\"id\") AND (\"r\".\"name\" = ?) "
        "LEFT JOIN \"teams\" AS \"t\" ON (\"r\".\"team_id\" = \"t\".\"id\") AND (\"t\".\"size\" >= ?) "
        "CROSS JOIN \"dates\" AS \"d\" WHERE \"u\".\"active\" = ? GROUP BY \"u\".\"id\", \"r\".\"id\" "
        "HAVING \"r\".\"id\" > ? LIMIT ?;"),
        {roleName, teamSize, true, 4, 10});
}

void sqlbuilder_unit_test::test_compile_join_validation()
{
    using namespace QSqlBuilder;
    const auto users = TableRef("users").as("u");
    const auto managers = TableRef("users").as("m");
    const auto on = users["manager_id"] == managers["id"];

    QVERIFY(std::holds_alternative<CompileError>(
        Selector(users, {users["id"], managers["id"]}).join(managers, on).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Selector(users, {users["id"]}).join(managers, OP::Clause::trustedSql(" ")).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Selector(users, {users["id"]}).join(managers, on, Join::CROSS).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Selector(users, {users["id"]}).crossJoin(TableRef("")).build()));
}

void sqlbuilder_unit_test::test_compile_crud()
{
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const QString label = QStringLiteral("r.id");
    const auto bytes = QByteArray::fromHex("004100ff");
    const auto date = QDate(2026, 12, 20);
    const auto number = QVariant::fromValue(qlonglong{5000000000});
    const auto null = typedNullString();
    auto filter = [&] {
        return (OP::EQ("label", label) || !OP::IN("id", {2, 3})) && OP::IS_NULL("note");
    };

    auto select = Selector("sample", {"id", "label"}).limit(9).offset(7)
        .where(OP::EQ("id", -1)).where(filter());
    const auto selectSql = QStringLiteral(
        "SELECT \"sample\".\"id\", \"sample\".\"label\" FROM \"sample\" "
        "WHERE ((\"label\" = ?) OR (NOT (\"id\" IN (?, ?)))) "
        "AND (\"note\" IS NULL) LIMIT ? OFFSET ?;");
    compareStatement(select.build(), selectSql, {label, 2, 3, 9, 7});
    compareStatement(select.build(), selectSql, {label, 2, 3, 9, 7});

    compareStatement(Inserter("sample", {"payload", "date", "amount", "note"})
                         .values({bytes, date, number, null})
                         .values({QByteArray("y"), date.addDays(1), 7, label})
                         .returning({"id"})
                         .build(),
        QStringLiteral("INSERT INTO \"sample\" (\"payload\", \"date\", \"amount\", \"note\") VALUES (?, ?, ?, ?), "
                       "(?, ?, ?, ?) RETURNING \"id\";"),
        {bytes, date, number, null, QByteArray("y"), date.addDays(1), 7, label});

    // set() binds in call order, before the WHERE ones
    compareStatement(Updater(QSqlBuilder::TableRef("sample")).set("amount", number).set("payload", bytes)
                         .where(OP::EQ("id", -1)).where(OP::EQ("label", label)).build(),
        QStringLiteral("UPDATE \"sample\" SET \"amount\" = ?, \"payload\" = ? WHERE \"label\" = ?;"),
        {number, bytes, label});

    compareStatement(Updater(QSqlBuilder::TableRef("sample")).set("amount", number).allRows().build(),
        QStringLiteral("UPDATE \"sample\" SET \"amount\" = ?;"), {number});

    compareStatement(Deleter(QSqlBuilder::TableRef("sample")).where(OP::EQ("id", number)).build(),
        QStringLiteral("DELETE FROM \"sample\" WHERE \"id\" = ?;"), {number});

    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void sqlbuilder_unit_test::test_compile_validation()
{
    using QSqlBuilder::CompileError;
    QVERIFY(std::holds_alternative<CompileError>(Selector("sample", {}).build()));
    QVERIFY(std::holds_alternative<CompileError>(Inserter("sample", {}).values({}).build()));
    QVERIFY(std::holds_alternative<CompileError>(Inserter("sample", {"id"}).values({}).build()));
    QVERIFY(std::holds_alternative<CompileError>(Inserter("sample", {"id"}).values({1}).values({2, 3}).build()));
    QVERIFY(std::holds_alternative<CompileError>(Inserter("sample", {"id"}).values({1}).returning({}).build()));
    // A RowInserter comes from values() alone: its constructor from an Inserter is Inserter's
    // own, and there is no other way to one without a row
    static_assert(!std::is_constructible_v<RowInserter, Inserter> && !std::is_default_constructible_v<RowInserter>);
    QVERIFY(std::holds_alternative<CompileError>(Updater(QSqlBuilder::TableRef("sample")).build()));
    QVERIFY(std::holds_alternative<CompileError>(Updater(QSqlBuilder::TableRef("sample")).set("a", 1).build()));
    QVERIFY_EXCEPTION_THROWN(Selector("sample", {"id"}).execute(), std::logic_error);
    QVERIFY_EXCEPTION_THROWN(Updater(QSqlBuilder::TableRef("sample")).set("a", 1).allRows().execute(), std::logic_error);
    QVERIFY_EXCEPTION_THROWN(Deleter(QSqlBuilder::TableRef("sample")).where(OP::EQ("a", 1)).execute(), std::logic_error);
}

void sqlbuilder_unit_test::test_join_and_order_enums()
{
    // Step 5 of #27: Join and Order are enum classes, and each enumerator is spelled as its
    // own SQL keyword in the renderer, no longer by a metatype; a value that is none of them
    // fails to build instead of rendering as nothing
    using namespace QSqlBuilder;
    using Status = ExecutionResult::Status;

    static_assert(std::is_enum_v<Join> && !std::is_convertible_v<Join, int> && !std::is_class_v<Join>);
    static_assert(std::is_enum_v<Order> && !std::is_convertible_v<Order, int> && !std::is_class_v<Order>);
    static_assert(!std::is_convertible_v<decltype(Join::LEFT), int> && !std::is_convertible_v<decltype(Order::DESC), int>);
    static_assert(std::is_invocable_v<RvalueSorts, Selector, QString, Order>);

    const auto refusal = [](const QSqlBuilder::CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<QSqlBuilder::CompileError>(&result);
        return error && error->message.contains(expected);
    };

    // Each JOIN type is its keyword, with the same spelling as before the enum class
    const auto users = TableRef("users").as("u");
    const auto roles = TableRef("roles").as("r");
    const auto on = users["role_id"] == roles["id"];
    const auto joined = [&](Join type) { return Selector(users, {users["id"]}).join(roles, on, type); };
    const auto prefix = QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" ");
    const auto suffix = QStringLiteral(" JOIN \"roles\" AS \"r\" ON \"u\".\"role_id\" = \"r\".\"id\";");
    compareStatement(joined(Join::INNER).build(), prefix + QStringLiteral("INNER") + suffix, {});
    compareStatement(joined(Join::LEFT).build(), prefix + QStringLiteral("LEFT") + suffix, {});
    compareStatement(joined(Join::RIGHT).build(), prefix + QStringLiteral("RIGHT") + suffix, {});
    compareStatement(Selector(users, {users["id"]}).crossJoin(roles).build(),
                     QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" CROSS JOIN \"roles\" AS \"r\";"), {});
    // join() defaults to INNER
    compareStatement(Selector(users, {users["id"]}).join(roles, on).build(), prefix + QStringLiteral("INNER") + suffix, {});

    // Each direction is its keyword, through the four overloads of orderBy()
    const auto sorted = [&](Order order) {
        return Selector(users, {users["id"]})
            .orderBy(users["name"], order)
            .orderBy(QStringLiteral("id"), order)
            .orderBy(RawSql("LOWER(name)"), order)
            .orderBy(COUNT(), order)
            .build();
    };
    const auto orderPrefix = QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" ORDER BY \"u\".\"name\" %1, \"u\".\"id\" %1, LOWER(name) %1, COUNT(*) %1;");
    compareStatement(sorted(Order::ASC), orderPrefix.arg(QStringLiteral("ASC")), {});
    compareStatement(sorted(Order::DESC), orderPrefix.arg(QStringLiteral("DESC")), {});

    // A value that is none of the enumerators fails to build on every dialect
    for (const Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
    {
        for (const Join type : {static_cast<Join>(7), static_cast<Join>(-1), static_cast<Join>(4)})
            QVERIFY2(refusal(joined(type).build(dialect), QStringLiteral("Unsupported JOIN type")),
                     "a JOIN type that is none of the enumerators compiled");
        for (const Order order : {static_cast<Order>(7), static_cast<Order>(-1), static_cast<Order>(2)})
            QVERIFY2(refusal(Selector(users, {users["id"]}).orderBy(QStringLiteral("id"), order).build(dialect),
                             QStringLiteral("Unsupported ORDER BY direction")),
                     "an ORDER BY direction that is neither ASC nor DESC compiled");
    }
    // ...with nothing built either when the invalid term is one among valid ones
    QVERIFY2(refusal(Selector(users, {users["id"]}).orderBy(QStringLiteral("id"), Order::ASC)
                      .orderBy(QStringLiteral("name"), static_cast<Order>(7)).build(),
                     QStringLiteral("Unsupported ORDER BY direction")),
             "an invalid direction after a valid one compiled");

    // On a connection the refusal is a compile error and nothing reaches the driver
    SKIP_WITHOUT_SQLITE();
    Query query(fixtureDatabase());
    const auto invalidJoin = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                                 .join(TableRef(SECOND_TABLE), OP::Clause::trustedSql(QStringLiteral("1 = 1")),
                                       static_cast<Join>(7))
                                 .execute();
    QCOMPARE(invalidJoin.status, Status::CompileError);
    QVERIFY(invalidJoin.rows.isEmpty());
    QVERIFY2(invalidJoin.error.databaseText().contains(QStringLiteral("Unsupported JOIN type")),
             qPrintable(invalidJoin.error.text()));
    const auto invalidOrder = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                                  .orderBy(QStringLiteral("_id"), static_cast<Order>(7))
                                  .execute();
    QCOMPARE(invalidOrder.status, Status::CompileError);
    QVERIFY(invalidOrder.rows.isEmpty());
    QVERIFY2(invalidOrder.error.databaseText().contains(QStringLiteral("Unsupported ORDER BY direction")),
             qPrintable(invalidOrder.error.text()));
}

/***************************************************************************************/

void sqlbuilder_unit_test::test_insert_returns_requested_columns()
{
    SKIP_WITHOUT_SQLITE();
    SKIP_WITHOUT_RETURNING();

    QVERIFY(exec(QStringLiteral(
        "CREATE TABLE discovered_key (\"a+b\" INTEGER PRIMARY KEY, a INTEGER, b INTEGER)")));

    // An INSERT neither asks for nor discovers a key: nothing comes back unless returning()
    // names it
    Query query(fixtureDatabase());
    const auto plain = query.insert(QStringLiteral("discovered_key"), {"a", "b"}).values({2, 3}).execute();
    QVERIFY2(plain, qPrintable(plain.error.text()));
    QCOMPARE(plain.rowsAffected, 1);
    QVERIFY(plain.rows.isEmpty());

    // What comes back is what returning() names, under that name and as an identifier: the
    // key column a+b, the rowid here, not the expression a + b
    const auto returned = query.insert(QStringLiteral("discovered_key"), {"a", "b"}).values({4, 5}).values({20, 30}).returning({"a+b"}).execute();
    QVERIFY2(returned, qPrintable(returned.error.text()));
    QCOMPARE(returned.rowsAffected, 2);
    QCOMPARE(returned.rows.size(), 2);
    QCOMPARE(returned.rows.first().value(QStringLiteral("a+b")).toInt(), 2);
    QCOMPARE(returned.rows.last().value(QStringLiteral("a+b")).toInt(), 3);
}

void sqlbuilder_unit_test::test_crud_bindings()
{
    SKIP_WITHOUT_SQLITE();

    const QString table = QStringLiteral("crud_sample");
    QVERIFY(exec(QStringLiteral("CREATE TABLE crud_sample ("
                                "id INTEGER PRIMARY KEY, label TEXT, payload BLOB, "
                                "day TEXT, amount INTEGER, note TEXT)")));
    Query query(fixtureDatabase());
    const QStringList fields{"id", "label", "payload", "day", "amount", "note"};
    auto invalidInsert = query.insert(table, fields).values({1});
    const auto mismatched = std::move(invalidInsert).execute();
    QVERIFY(!mismatched);
    QCOMPARE(mismatched.status, QSqlBuilder::ExecutionResult::Status::CompileError);
    QCOMPARE(mismatched.rowsAffected, -1);
    QVERIFY(mismatched.rows.isEmpty());
    QCOMPARE(query.lastError().type(), QSqlError::StatementError);

    const auto emptyUpdate = query.update(table).execute();
    QVERIFY(!emptyUpdate);
    QCOMPARE(emptyUpdate.status, QSqlBuilder::ExecutionResult::Status::CompileError);
    QCOMPARE(query.lastError().type(), QSqlError::StatementError);

    // A SELECT that ran and found nothing is a success with no rows, not a failure
    const auto empty = query.select(table, {"id"}).execute();
    QVERIFY(empty);
    QVERIFY(empty.rows.isEmpty());
    QVERIFY(!empty.error.isValid());
    QVERIFY(!query.hasError());

    SKIP_WITHOUT_RETURNING();
    const QString label = QStringLiteral("  O'Brien ? :name \u0416  ");
    const QString secondLabel = QStringLiteral("r.id");
    const auto bytes = QByteArray::fromHex("004100ff");
    const auto date = QDate(2026, 12, 20);
    const auto amount = QVariant::fromValue(qlonglong{5000000000});
    const auto null = typedNullString();
    const QVariantList first{1, label, bytes, date, amount, null};
    const QVariantList second{2, secondLabel, QByteArray("y"), date, amount, QStringLiteral("present")};
    auto insert = query.insert(table, fields).values(first).values(second);
    const auto offline = Inserter(table, fields).values(first).values(second).build(QSqlBuilder::Dialect::SQLite);
    const auto* expected = std::get_if<QSqlBuilder::CompiledQuery>(&offline);
    QVERIFY(expected);
    compareStatement(insert.build(), expected->sql(), expected->bindings());
    const auto inserted = query.insert(table, fields).values(first).values(second).returning({"id"}).execute();
    QVERIFY2(inserted, qPrintable(inserted.error.text()));
    QCOMPARE(inserted.rowsAffected, 2);
    QCOMPARE(returnedColumn(inserted.rows, QStringLiteral("id")), (QVariantList{1, 2}));

    const auto rows = query.select(table, fields).where(OP::EQ("label", label) && OP::IS_NULL("note")).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    const auto row = rows.constFirst();
    QCOMPARE(row.value("label").toString(), label);
    QCOMPARE(row.value("payload").toByteArray(), bytes);
    QCOMPARE(row.value("day").toDate(), date);
    QCOMPARE(row.value("amount").toLongLong(), amount.toLongLong());
    QVERIFY(row.value("note").isNull());

    QVERIFY(exec(QStringLiteral("CREATE TABLE r (id INTEGER PRIMARY KEY)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO r (id) VALUES (1), (2)")));
    // string projections go with a structured join: the name shared by both
    // sources is qualified by hand, the unique one is left to the database, strictly quoted
    const auto sample = QSqlBuilder::TableRef(table);
    const auto r = QSqlBuilder::TableRef(QStringLiteral("r"));
    auto joined = query.select(QSqlBuilder::TableRef(table),
                      {QSqlBuilder::ColumnRef::qualified({table, QStringLiteral("id")}),
                       QSqlBuilder::ColumnRef(QStringLiteral("label"))})
        .join(r, sample["id"] == r["id"])
        .where(OP::EQ(QStringLiteral("label"), secondLabel)
               && !(OP::EQ(table + QStringLiteral(".id"), 1) || OP::IS_NULL(QStringLiteral("label"))));
    compareStatement(joined.build(), QStringLiteral(
        "SELECT \"crud_sample\".\"id\", `label` FROM \"crud_sample\" INNER JOIN \"r\" ON `crud_sample`.`id` = `r`.`id` "
        "WHERE (`label` = ?) AND (NOT ((`crud_sample`.`id` = ?) OR (`label` IS NULL)));"),
        {secondLabel, 1});
    const auto joinedRows = std::move(joined).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(joinedRows.size(), 1);
    QCOMPARE(joinedRows.constFirst().value("label").toString(), secondLabel);

    const auto updated = query.update(table).set("note", null).where(OP::EQ("id", 1)).where(OP::EQ("id", 2)).execute();
    QVERIFY2(updated, qPrintable(updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);

    // An empty IN matches nothing: the DELETE runs, succeeds and removes no row
    const auto none = query.deleteFrom(table).where(OP::IN("id", {})).execute();
    QVERIFY2(none, qPrintable(none.error.text()));
    QCOMPARE(none.rowsAffected, 0);
    QVERIFY(!query.hasError());

    const auto removed = query.deleteFrom(table).where(OP::EQ("id", 1)).execute();
    QVERIFY2(removed, qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    const auto remaining = query.select(table, {"label", "note"}).execute().rows;
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining.constFirst().value("label").toString(), secondLabel);
    QVERIFY(remaining.constFirst().value("note").isNull());
}

void sqlbuilder_unit_test::test_raw_sql()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());
    QSqlQuery raw = query.executeSql(QStringLiteral("SELECT _id, name FROM some_object LIMIT 3;"));
    QVERIFY(!query.hasError());

    int rows = 0;
    while (raw.next())
    {
        QVERIFY(raw.value(QStringLiteral("_id")).isValid());
        ++rows;
    }
    QCOMPARE(rows, 3);
}

// Raw SQL with its values bound (issue #37), on SQLite
void sqlbuilder_unit_test::test_raw_sql_bindings()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE raw_sample (id INTEGER PRIMARY KEY, k TEXT NOT NULL, "
                                "label TEXT, payload BLOB)")));
    Query query(fixtureDatabase());
    const QString insert = QStringLiteral("INSERT INTO raw_sample (k, label, payload) VALUES (?, ?, ?)");
    const QString label = QStringLiteral("O'Brien \"quoted\" \\ \u0416");
    const QByteArray blob = QByteArray::fromHex("004100ff00");

    // the values in placeholder order, unescaped, a typed NULL among them
    QVERIFY(query.executeSql(insert, {QStringLiteral("first"), label, blob}).isActive());
    QVERIFY(query.executeSql(QStringLiteral("INSERT INTO raw_sample (k, label) VALUES (?, ?)"),
                             {QStringLiteral("second"), typedNullString()})
                .isActive());
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));

    QSqlQuery rows = query.executeSql(QStringLiteral("SELECT k, label, payload FROM raw_sample ORDER BY id"), {});
    QVERIFY(rows.isActive());
    QVERIFY(!query.hasError());
    QVERIFY(rows.next());
    QCOMPARE(rows.value(0).toString(), QStringLiteral("first"));
    QCOMPARE(rows.value(1).toString(), label);
    QCOMPARE(rows.value(2).toByteArray(), blob);
    QVERIFY(rows.next());
    QCOMPARE(rows.value(0).toString(), QStringLiteral("second"));
    QVERIFY(rows.value(1).isNull());
    QVERIFY(rows.value(2).isNull());
    QVERIFY(!rows.next());

    // each value is its own parameter: the text with its quotes and backslashes and the
    // blob with its NUL bytes find the row together, as parameters
    QSqlQuery byValue = query.executeSql(
        QStringLiteral("SELECT id FROM raw_sample WHERE label = ? AND payload = ?"), {label, blob});
    QVERIFY(byValue.isActive());
    QVERIFY(byValue.next());
    QCOMPARE(byValue.value(0).toInt(), 1);
    QVERIFY(!byValue.next());

    // a statement SQLite does not prepare: the driver's error is recorded as it is, on the
    // Query and on the returned query alike
    QSqlQuery unprepared = query.executeSql(
        QStringLiteral("SELECT no_such_column FROM raw_sample WHERE k = ?"), {QStringLiteral("first")});
    QVERIFY(!unprepared.isActive());
    QVERIFY(query.hasError());
    QVERIFY2(query.lastError().databaseText().contains(QStringLiteral("no_such_column")),
             qPrintable(query.lastError().text()));
    QCOMPARE(unprepared.lastError().text(), query.lastError().text());

    // one it prepares and the engine refuses to run
    QSqlQuery refused = query.executeSql(QStringLiteral("INSERT INTO raw_sample (k, label) VALUES (?, ?)"),
                                         {typedNullString(), QStringLiteral("NULL into NOT NULL")});
    QVERIFY(!refused.isActive());
    QVERIFY(query.hasError());
    QVERIFY2(query.lastError().databaseText().contains(QStringLiteral("NOT NULL")),
             qPrintable(query.lastError().text()));
    QCOMPARE(refused.lastError().text(), query.lastError().text());

    QSqlQuery count = query.executeSql(QStringLiteral("SELECT COUNT(*) FROM raw_sample"), {});
    QVERIFY(count.isActive());
    QVERIFY(count.next());
    QCOMPARE(count.value(0).toInt(), 2);
    QVERIFY(!query.hasError());

    // inside a transaction the failure is the first one: nothing more reaches the connection,
    // bound or plain, and the rollback takes the earlier write back
    QSqlError failure;
    const auto tx = query.transact([&]{
        QVERIFY(query.executeSql(QStringLiteral("INSERT INTO raw_sample (k) VALUES (?)"),
                                 {QStringLiteral("rolled back")})
                    .isActive());
        QVERIFY(!query.executeSql(QStringLiteral("INSERT INTO raw_sample (k, label) VALUES (?, ?)"),
                                  {typedNullString(), QStringLiteral("x")})
                     .isActive());
        failure = query.lastError();

        const QSqlQuery later = query.executeSql(QStringLiteral("INSERT INTO raw_sample (k) VALUES (?)"),
                                                  {QStringLiteral("never sent")});
        QVERIFY(!later.isActive());
        QCOMPARE(query.lastError().type(), QSqlError::TransactionError);
        QVERIFY(query.lastError().databaseText().contains(failure.databaseText()));
        QVERIFY(!query.executeSql(QStringLiteral("INSERT INTO raw_sample (k) VALUES ('never sent either')")).isActive());
        QCOMPARE(query.lastError().type(), QSqlError::TransactionError);
    });
    QCOMPARE(tx.status, QSqlBuilder::TransactionStatus::RolledBack);
    QCOMPARE(tx.error.text(), failure.text());
    QCOMPARE(query.lastError().text(), failure.text());

    QSqlQuery left = query.executeSql(
        QStringLiteral("SELECT COUNT(*) FROM raw_sample WHERE k LIKE 'rolled%' OR k LIKE 'never%'"), {});
    QVERIFY(left.next());
    QCOMPARE(left.value(0).toInt(), 0);
    QVERIFY(!query.hasError());

    // a closed connection is refused before the driver, as with the overload without values
    QVERIFY(!addConnection(QStringLiteral("raw_closed"), databaseFile()).isEmpty());
    {
        QSqlDatabase db = QSqlDatabase::database(QStringLiteral("raw_closed"), false);
        Query closed(db);
        QSqlQuery before = closed.executeSql(QStringLiteral("SELECT COUNT(*) FROM raw_sample"), {});
        QVERIFY(before.next());
        db.close();

        const QSqlQuery detached = closed.executeSql(QStringLiteral("SELECT 1"), {1});
        QVERIFY(!detached.isActive());
        QVERIFY(detached.driver() != db.driver());
        QVERIFY(closed.hasError());
        QCOMPARE(closed.lastError().type(), QSqlError::ConnectionError);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("raw_closed"));
}

void sqlbuilder_unit_test::test_select_basic()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());
    const auto result = query.select(TARGET_TABLE, QStringList() << "_id" << "name")
                                .orderBy(QStringLiteral("_id"), Order::DESC)
                                .limit(3)
                                .offset(1)
                                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first()[QStringLiteral("_id")].toInt(), 4);
    QCOMPARE(result.first()[QStringLiteral("name")].toString(), QStringLiteral("NULL_PARENT"));
}

void sqlbuilder_unit_test::test_select_star()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    const auto result = query.selectAll(TARGET_TABLE)
                                .orderBy(QStringLiteral("_id"), Order::ASC)
                                .limit(5)
                                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 5);
    QCOMPARE(result.first().count(), 6);

    const auto star = query.selectAll(TARGET_TABLE)
                                .orderBy(QStringLiteral("_id"), Order::ASC)
                                .limit(5)
                                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(star.count(), 5);
    QCOMPARE(star.first().count(), 6);
}

void sqlbuilder_unit_test::test_where_operations()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    auto result = query.select(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::EQ(QStringLiteral("_otype"), 42)).execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 2);

    result = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("_otype"), 42) && OP::LT(QStringLiteral("_id"), 2))
                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first()[QStringLiteral("_id")].toInt(), 1);

    result = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("_otype"), 42) || OP::EQ(QStringLiteral("_otype"), 999))
                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 3);

    result = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                .where(!OP::EQ(QStringLiteral("_otype"), 42))
                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 3);

    result = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                .where(OP::IN(QStringLiteral("_id"), QVariantList {2, 31}))
                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first()[QStringLiteral("_id")].toInt(), 2);

    // quoting survives the whole path: string with quotes round-trips
    result = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("O'Brien")))
                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first()[QStringLiteral("_id")].toInt(), 5);

    result = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("NULL_PARENT")) && OP::IS_NULL(QStringLiteral("_parent")))
                .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
}

void sqlbuilder_unit_test::test_select_functions()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    const QSqlBuilder::TableRef table(TARGET_TABLE);
    auto result = query.select(table, {QSqlBuilder::RawSql("COUNT(*)").as("lol")}).execute().rows;
    QVERIFY(!query.hasError());
    QVERIFY(!result.isEmpty());
    QCOMPARE(result.first()[QStringLiteral("lol")].toInt(), 5);

    result = query.select(table, {QSqlBuilder::RawSql("SUM(_id)").as("strange_sum")}).execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.first()[QStringLiteral("strange_sum")].toInt(), 15);

    result = query.select(table, {QSqlBuilder::RawSql("MAX(_id)").as("max_id")}).execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.first()[QStringLiteral("max_id")].toInt(), 5);
}

void sqlbuilder_unit_test::test_select_projection_names()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());
    const auto table = TableRef::qualified({"main", TARGET_TABLE}).as("select");
    const auto filter = (table["_id"] == QVariant(2)) && (table["name"] == "NAME_2");
    const auto rows = query.select(table, {table["_id"].as("id"), ColumnRef("name").as("display_name")})
                          .where(filter).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().value("id").toInt(), 2);
    QCOMPARE(rows.first().value("display_name").toString(), QStringLiteral("NAME_2"));

    auto duplicate = query.select(table, {table["_id"], RawSql("0 AS _id")}).where(table["_id"] == -1);
    QVERIFY(std::holds_alternative<CompiledQuery>(duplicate.build()));
    // The result names are checked before any row is mapped: a failure, and no rows
    const auto conflicting = std::move(duplicate).execute();
    QVERIFY(!conflicting);
    QCOMPARE(conflicting.status, QSqlBuilder::ExecutionResult::Status::ExecError);
    QVERIFY(conflicting.rows.isEmpty());
    QCOMPARE(query.lastError().type(), QSqlError::StatementError);
    QVERIFY(query.lastError().databaseText().contains(QStringLiteral("Duplicate SELECT result name: _id")));
}

void sqlbuilder_unit_test::test_missing_projected_column()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());
    const auto field = QStringLiteral("naem");
    const auto byName = query.select(TARGET_TABLE, {field}).execute();
    QVERIFY(!byName);
    QVERIFY(byName.rows.isEmpty());
    QCOMPARE(query.lastError().text(), byName.error.text());
    QCOMPARE(byName.error.type(), QSqlError::StatementError);
    QVERIFY2(byName.error.databaseText().contains(field), qPrintable(byName.error.text()));

    const auto table = TableRef(TARGET_TABLE).as("u");
    const auto byReference = query.select(table, {ColumnRef(field)}).execute();
    QVERIFY(!byReference);
    QVERIFY(byReference.rows.isEmpty());
    QCOMPARE(byReference.error.type(), QSqlError::StatementError);
    QVERIFY2(byReference.error.databaseText().contains(field), qPrintable(byReference.error.text()));
}

void sqlbuilder_unit_test::test_insert_returning()
{
    SKIP_WITHOUT_RETURNING();

    Query query(fixtureDatabase());
    const QStringList fields{QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")};

    // Without returning() nothing is asked for: the count is the driver's and there are no rows
    const auto plain = query.insert(TARGET_TABLE, fields)
                           .values({1, QStringLiteral("GUID_PLAIN"), QStringLiteral("PLAIN")})
                           .execute();
    QVERIFY2(plain, qPrintable(plain.error.text()));
    QCOMPARE(plain.rowsAffected, 1);
    QVERIFY(plain.rows.isEmpty());
    QVERIFY(!query.hasError());

    // A single row: the key comes back because returning() names it
    const auto inserted = query.insert(TARGET_TABLE, fields)
                              .values({42, QStringLiteral("LOL"), QStringLiteral("TEST")})
                              .returning({"_id"})
                              .execute();
    QVERIFY2(inserted, qPrintable(inserted.error.text()));
    QCOMPARE(inserted.rowsAffected, 1);
    QCOMPARE(inserted.rows.size(), 1);
    QVERIFY(inserted.rows.first().value(QStringLiteral("_id")).toInt() > 0);
    QVERIFY(!query.hasError());

    const auto stored = query.select(TARGET_TABLE, {QStringLiteral("name")})
                            .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TEST")))
                            .execute();
    QVERIFY2(stored, qPrintable(stored.error.text()));
    QCOMPARE(stored.rows.count(), 1);

    // A bulk INSERT returns one row per value list, in their order
    const auto multi = query.insert(TARGET_TABLE, fields)
                           .values({42, QStringLiteral("LOL66"), QStringLiteral("TEST66")})
                           .values({66, QStringLiteral("LOL77"), QStringLiteral("TEST77")})
                           .returning({"_id"})
                           .execute();
    QVERIFY2(multi, qPrintable(multi.error.text()));
    QCOMPARE(multi.rowsAffected, 2);
    QCOMPARE(multi.rows.size(), 2);
    QVERIFY(multi.rows.first().value(QStringLiteral("_id")).toInt()
            < multi.rows.last().value(QStringLiteral("_id")).toInt());

    const auto quoted = query.insert(TARGET_TABLE, fields)
                            .values({123, QStringLiteral("GUID_&&%$%$#$_GUID_"), QStringLiteral("TO_DELETE")})
                            .returning({"_id"})
                            .execute();
    QVERIFY2(quoted, qPrintable(quoted.error.text()));
    QCOMPARE(quoted.rows.size(), 1);

    const auto check = query.select(TARGET_TABLE, {QStringLiteral("name")})
                          .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TO_DELETE")))
                          .execute();
    QVERIFY2(check, qPrintable(check.error.text()));
    QCOMPARE(check.rows.count(), 1);

    const auto removed = query.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), quoted.rows.first().value(QStringLiteral("_id"))))
                             .execute();
    QVERIFY2(removed, qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
}

void sqlbuilder_unit_test::test_insert_wrong_usage()
{
    SKIP_WITHOUT_RETURNING();

    Query query(fixtureDatabase());

    // Too many and too few values: refused before the driver, with no row and no count
    const auto tooMany = query.insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("name"), QStringLiteral("guid")})
                             .values({42, QStringLiteral("HELLO"), QStringLiteral("WORLD"), QStringLiteral("OOPS"),
                                      QStringLiteral("EXTRA"), QStringLiteral("DATA")})
                             .execute();
    QVERIFY(!tooMany);
    QCOMPARE(tooMany.status, QSqlBuilder::ExecutionResult::Status::CompileError);
    QCOMPARE(tooMany.rowsAffected, -1);
    QVERIFY(tooMany.rows.isEmpty());
    QVERIFY(query.hasError());

    const auto tooFew = query.insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("name"), QStringLiteral("guid")})
                            .values({42, QStringLiteral("OH_I_FORGOT_TO_ADD_MORE_DATA")})
                            .execute();
    QVERIFY(!tooFew);
    QCOMPARE(tooFew.status, QSqlBuilder::ExecutionResult::Status::CompileError);
    QVERIFY(tooFew.rows.isEmpty());
    QVERIFY(query.hasError());
}

void sqlbuilder_unit_test::test_insert_in_transaction()
{
    SKIP_WITHOUT_RETURNING();

    Query query(fixtureDatabase());

    const auto transaction = query.transact([&]{
        const auto inserted = query.insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                                  .values({33, QStringLiteral("GUID_TRXINS"), QStringLiteral("TRX_INSERT")})
                                  .values({33, QStringLiteral("GUID_TRXINS2"), QStringLiteral("TRX_INSERT")})
                                  .returning({"_id"})
                                  .execute();
        QVERIFY(inserted);
        QCOMPARE(inserted.rows.count(), 2);
        QVERIFY(!query.hasError());
    });
    QVERIFY(transaction.committed());

    const auto check = query.selectAll(TARGET_TABLE).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_INSERT"))).execute();
    QVERIFY2(check, qPrintable(check.error.text()));
    QCOMPARE(check.rows.count(), 2);
}

void sqlbuilder_unit_test::test_update()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    const auto updated = query.update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("UPDATED"))
                             .where(OP::EQ(QStringLiteral("_id"), 2))
                             .execute();
    QVERIFY2(updated, qPrintable(updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);
    QVERIFY(!query.hasError());

    const auto result = query.select(TARGET_TABLE, {QStringLiteral("descr")}).where(OP::EQ(QStringLiteral("_id"), 2)).execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first()[QStringLiteral("descr")].toString(), QStringLiteral("UPDATED"));

    // No row matched: the statement ran, so this is a success with a count of zero
    const auto noMatch = query.update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("NOPE"))
                             .where(OP::EQ(QStringLiteral("_id"), -11))
                             .execute();
    QVERIFY2(noMatch, qPrintable(noMatch.error.text()));
    QCOMPARE(noMatch.rowsAffected, 0);
    QVERIFY(!noMatch.error.isValid());
    QVERIFY(!query.hasError());
}

void sqlbuilder_unit_test::test_delete()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                "(7, 'GUID_DEL', 'TO_DELETE_RAW')")));

    Query query(fixtureDatabase());

    const auto victim = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                            .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TO_DELETE_RAW")))
                            .execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(victim.count(), 1);
    const int victimId = victim.first()[QStringLiteral("_id")].toInt();

    const auto removed = query.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), victimId)).execute();
    QVERIFY2(removed, qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    QVERIFY(!query.hasError());

    const auto check = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                           .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TO_DELETE_RAW")))
                           .execute();
    QVERIFY2(check, qPrintable(check.error.text()));
    QVERIFY(check.rows.isEmpty());

    // No row matched: a success with a count of zero, not an error
    const auto noMatch = query.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), -11)).execute();
    QVERIFY2(noMatch, qPrintable(noMatch.error.text()));
    QCOMPARE(noMatch.rowsAffected, 0);
    QVERIFY(!query.hasError());
}

void sqlbuilder_unit_test::test_transaction_commit()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    const auto ok = query.transact([&]{
        query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(55, 'GUID_TR1', 'TRX_COMMIT')"));
        QVERIFY(!query.hasError());
    });
    QVERIFY(ok.committed());
    QVERIFY(!query.hasError());

    const auto check = query.selectAll(TARGET_TABLE).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_COMMIT"))).execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(check.count(), 1);
}

void sqlbuilder_unit_test::test_transaction_rollback()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    const auto ok = query.transact([&]{
        query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(56, 'GUID_TR2', 'TRX_ROLLBACK')"));
        QVERIFY(!query.hasError());

        query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(57, NULL, 'TRX_ROLLBACK_BAD')"));
        QVERIFY(query.hasError());
    });
    QCOMPARE(ok.status, QSqlBuilder::TransactionStatus::RolledBack);

    const auto check = query.selectAll(TARGET_TABLE).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_ROLLBACK"))).execute().rows;
    QVERIFY(!query.hasError());
    QVERIFY(check.isEmpty());
}

void sqlbuilder_unit_test::test_nested_transaction()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    // Nested transactions are refused by the library on every engine: SQLite
    // would fail the inner BEGIN, PostgreSQL would let the inner COMMIT commit
    // the outer transaction as well. The inner call reports why, its body
    // never runs and the outer transaction goes on to commit.
    std::optional<QSqlBuilder::TransactionResult> nested;
    std::optional<QSqlBuilder::TransactionResult> again;
    bool ran = false;
    const auto transaction = query.transact([&]{
        query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(57, 'GUID_TR3', 'TRX_OUTER')"));
        QVERIFY(!query.hasError());

        nested = query.transact([&]{
            ran = true;
            query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(58, 'GUID_TR4', 'TRX_INNER')"));
        });
        QVERIFY(!ran);

        // A second attempt inside the same transaction is refused the same way
        again = query.transact([&]{ ran = true; });
        QVERIFY(!ran);
    });
    QVERIFY(transaction.committed());

    QVERIFY(nested.has_value());
    QCOMPARE(nested->status, QSqlBuilder::TransactionStatus::BeginFailed);
    QVERIFY(nested->error.isValid());
    QVERIFY(!nested->rollbackError.isValid());
    QVERIFY(again.has_value());
    QCOMPARE(again->status, QSqlBuilder::TransactionStatus::BeginFailed);
    QVERIFY(nested->error.isValid());
    QVERIFY(!nested->rollbackError.isValid());

    const auto outer = query.selectAll(TARGET_TABLE).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_OUTER"))).execute().rows;
    QVERIFY(!query.hasError());
    QCOMPARE(outer.count(), 1);

    const auto inner = query.selectAll(TARGET_TABLE).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_INNER"))).execute().rows;
    QVERIFY(!query.hasError());
    QVERIFY(inner.isEmpty());
}

void sqlbuilder_unit_test::test_join()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;

    Query query(fixtureDatabase());
    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);

    // ORDER BY uses an unambiguous column: SQLite resolves ORDER BY against
    // the source tables (both have _id), PostgreSQL against output columns
    const auto result = query.select(entries, {entries["_id"], entries["some_text"], objects["name"], objects["guid"]})
                            .join(objects, entries["some_fkey"] == objects["_id"])
                            .orderBy(QStringLiteral("some_text"), Order::ASC)
                            .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first()[QStringLiteral("_id")].toInt(), 1);
    QCOMPARE(result.first()[QStringLiteral("some_text")].toString(), QStringLiteral("OT_1"));
    QCOMPARE(result.first()[QStringLiteral("name")].toString(), QStringLiteral("NAME_1"));

    // unknown qualified join column is reported as an error by both SQLite
    // and PostgreSQL
    const auto broken = query.select(entries, {entries["some_text"]})
                            .join(objects, entries["some_fkey"] == objects["_id_OOOPS"])
                            .execute().rows;
    QVERIFY(query.hasError());
    QVERIFY(broken.isEmpty());
    QVERIFY2(query.lastError().databaseText().contains(QStringLiteral("_id_OOOPS")),
             qPrintable(query.lastError().text()));
}

void sqlbuilder_unit_test::test_join_ambiguous_name()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;

    Query query(fixtureDatabase());
    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto on = entries["some_fkey"] == objects["_id"];

    // A bare name shared by both sources is left to the database, which refuses
    // it: nothing picks a side for the caller, not in a projection, not in WHERE
    const auto refused = [](const QSqlBuilder::SelectResult& result) {
        return !result && result.rows.isEmpty()
            && result.error.databaseText().contains(QStringLiteral("ambiguous column name: _id"));
    };
    QVERIFY2(refused(query.select(entries, {ColumnRef("_id"), entries["some_text"]}).join(objects, on).execute()),
             qPrintable(query.lastError().text()));
    QVERIFY2(refused(query.select(SECOND_TABLE, {"_id"}).join(objects, on).execute()), qPrintable(query.lastError().text()));
    QVERIFY2(refused(query.select(entries, {entries["some_text"]}).join(objects, on)
                         .where(OP::IN("_id", QVariantList {1}))
                         .execute()),
             qPrintable(query.lastError().text()));

    // which _id is meant is written, not inferred
    const auto column = [](const QList<QVariantMap>& rows, const QString& key) {
        QStringList values;
        for (const auto& row : rows)
            values << row.value(key).toString();
        return values;
    };
    auto rows = query.select(entries, {entries["_id"], entries["some_text"], objects["name"]})
                    .join(objects, on)
                    .orderBy(QStringLiteral("some_text"), Order::ASC)
                    .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(column(rows, QStringLiteral("_id")), (QStringList {"1", "2", "3"}));
    QCOMPARE(column(rows, QStringLiteral("name")), (QStringList {"NAME_1", "NAME_1", "NAME_2"}));

    // the joined table's _id, filtered on that very column
    rows = query.select(entries, {objects["_id"], entries["some_text"]})
               .join(objects, on)
               .where(OP::IN(objects["_id"], QVariantList {1, 2}))
               .orderBy(QStringLiteral("some_text"), Order::ASC)
               .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(column(rows, QStringLiteral("_id")), (QStringList {"1", "1", "2"}));
}

void sqlbuilder_unit_test::test_multiple_joins()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;

    Query query(fixtureDatabase());
    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto dates = TableRef(THIRD_TABLE);

    auto result = query.select(entries, {entries["_id"], entries["some_text"], objects["name"], objects["guid"],
                                          dates["some_date"]})
                      .join(objects, entries["some_fkey"] == objects["_id"])
                      .join(dates, entries["date_fkey"] == dates["_id"])
                      .where(OP::IN(entries["_id"], QVariantList {1, 2, 3}))
                      .orderBy(QStringLiteral("some_text"), Order::ASC)
                      .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first()[QStringLiteral("_id")].toInt(), 1);
    QCOMPARE(result.first()[QStringLiteral("some_date")].toString(), QStringLiteral("2026-01-01"));

    // the same _id in three sources: one output name per column, the source spelled out
    result = query.select(entries, {entries["_id"], objects["_id"].as("object_id"), dates["_id"].as("date_id")})
                 .join(objects, entries["some_fkey"] == objects["_id"])
                 .join(dates, entries["date_fkey"] == dates["_id"])
                 .orderBy(QStringLiteral("some_text"), Order::ASC)
                 .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    const auto triple = [](const QVariantMap& map) {
        return QStringList {map.value(QStringLiteral("_id")).toString(),
                            map.value(QStringLiteral("object_id")).toString(),
                            map.value(QStringLiteral("date_id")).toString()};
    };
    QCOMPARE(triple(result.at(0)), (QStringList {"1", "1", "1"}));
    QCOMPARE(triple(result.at(1)), (QStringList {"2", "1", "2"}));
    QCOMPARE(triple(result.at(2)), (QStringList {"3", "2", "3"}));
}

void sqlbuilder_unit_test::test_omitted_projection_with_join()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;

    Query query(fixtureDatabase());
    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto dates = TableRef(THIRD_TABLE);

    // selectAll() means "every column of the base table": they stay with it, whatever else is joined
    auto select = query.selectAll(SECOND_TABLE)
                      .join(objects, entries["some_fkey"] == objects["_id"])
                      .join(dates, entries["date_fkey"] == dates["_id"])
                      .where(OP::IN(entries["_id"], QVariantList {1, 2, 3}))
                      .orderBy(QStringLiteral("some_text"), Order::ASC);
    compareStatement(select.build(), QStringLiteral(
        "SELECT \"other_table\".* FROM \"other_table\" "
        "INNER JOIN \"some_object\" ON `other_table`.`some_fkey` = `some_object`.`_id` "
        "INNER JOIN \"third_table\" ON `other_table`.`date_fkey` = `third_table`.`_id` "
        "WHERE `other_table`.`_id` IN (?, ?, ?) ORDER BY `some_text` ASC;"), {1, 2, 3});
    const auto rows = std::move(select).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows.first().size(), 4);
    QCOMPARE(rows.first().value(QStringLiteral("_id")).toInt(), 1);
    QCOMPARE(rows.first().value(QStringLiteral("some_text")).toString(), QStringLiteral("OT_1"));
}

void sqlbuilder_unit_test::test_join_bare_names()
{
    using namespace QSqlBuilder;

    // Review of #27: next to a JOIN nothing qualifies a bare reference. On the dialect with a
    // stricter quote it takes that one, in a projection, in an aggregate argument and in a
    // GROUP BY or ORDER BY term; a qualified reference, an alias and a table are as they were
    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto on = entries["_id"] == objects["_id"];
    const QString from = QStringLiteral(
        "FROM \"other_table\" INNER JOIN \"some_object\" ON `other_table`.`_id` = `some_object`.`_id` ");
    compareStatement(Selector(SECOND_TABLE, {"some_text"}).join(objects, on)
                         .groupBy(QStringLiteral("some_fkey"))
                         .orderBy(QStringLiteral("some_text"), Order::DESC)
                         .build(Dialect::SQLite),
                      QStringLiteral("SELECT `some_text` ") + from + "GROUP BY `some_fkey` ORDER BY `some_text` DESC;",
                      {});
    compareStatement(Selector(entries, {COUNT(ColumnRef("some_fkey")).as("per_key"), entries["some_fkey"]})
                         .join(objects, on)
                         .groupBy(entries["some_fkey"])
                         .build(Dialect::SQLite),
                      QStringLiteral("SELECT COUNT(`some_fkey`) AS \"per_key\", \"other_table\".\"some_fkey\" ") + from
                          + "GROUP BY \"other_table\".\"some_fkey\";",
                      {});
    // ...and on the other dialects the strict quote is the ordinary one
    compareStatement(Selector(SECOND_TABLE, {"some_text"}).join(objects, on)
                         .groupBy(QStringLiteral("some_fkey"))
                         .orderBy(QStringLiteral("some_text"), Order::DESC)
                         .build(Dialect::SqlServer),
                      QStringLiteral("SELECT [some_text] FROM [other_table] "
                                     "INNER JOIN [some_object] ON [other_table].[_id] = [some_object].[_id] "
                                     "GROUP BY [some_fkey] ORDER BY [some_text] DESC;"),
                      {});

    // SQLite can read a double-quoted name that resolves to nothing as a string literal: a
    // misspelled GROUP BY or ORDER BY term would group or sort by a constant of that text, a
    // misspelled projection return it and a misspelled aggregate argument count it. Strictly
    // quoted, the database has to resolve the name, and a name that is a column resolves as
    // it did
    SKIP_WITHOUT_SQLITE();

    // Whether this SQLite reads an unknown double-quoted name as a string at all: where it
    // does, only the quoting stands between a typo and a constant
    {
        Query probe(fixtureDatabase());
        QSqlQuery literal = probe.executeSql(QStringLiteral("SELECT \"no_such_name\" FROM some_object LIMIT 1"));
        const bool folds = literal.next() && literal.value(0).toString() == QStringLiteral("no_such_name");
        qInfo().noquote() << "SQLite" << m_sqliteVersion << (folds ? "reads" : "rejects")
                          << "an unknown double-quoted name as a string";
    }

    Query query(fixtureDatabase());
    using Status = SelectResult::Status;
    QString problem;
    // A statement the database refuses says so: its status is not Success, it carries the
    // error, and it brings back no row
    const auto refuses = [&](Selector selector, const char* what) {
        const auto result = std::move(selector).execute();
        const bool refused = result.status != Status::Success && result.error.isValid() && result.rows.isEmpty()
                             && query.hasError();
        if (!refused)
            problem = QStringLiteral("%1: status %2, %3 row(s), %4")
                          .arg(QString::fromLatin1(what)).arg(static_cast<int>(result.status)).arg(result.rows.size())
                          .arg(query.lastError().text());
        return refused;
    };
    QVERIFY2(refuses(query.select(entries, {COUNT().as("total")}).join(objects, on).groupBy(QStringLiteral("idd")),
                     "a missing GROUP BY name"),
             qPrintable(problem));
    QVERIFY2(refuses(query.select(entries, {entries["some_text"]}).join(objects, on)
                         .orderBy(QStringLiteral("idd"), Order::ASC),
                     "a missing ORDER BY name"),
             qPrintable(problem));
    QVERIFY2(refuses(query.select(SECOND_TABLE, {"idd"}).join(objects, on), "a missing projection name"),
             qPrintable(problem));
    QVERIFY2(refuses(query.select(entries, {COUNT(ColumnRef("idd")).as("total")}).join(objects, on),
                     "a missing aggregate argument"),
             qPrintable(problem));

    // The same statements by a name that is a column: three rows, sorted and grouped by it
    const auto sorted = query.select(SECOND_TABLE, {"some_text"}).join(objects, on)
                            .orderBy(QStringLiteral("some_text"), Order::DESC)
                            .execute();
    QVERIFY2(sorted.succeeded(), qPrintable(sorted.error.text()));
    QCOMPARE(returnedColumn(sorted.rows, QStringLiteral("some_text")),
             (QVariantList{QStringLiteral("OT_3"), QStringLiteral("OT_2"), QStringLiteral("OT_1")}));

    const auto grouped = query.select(entries, {entries["some_fkey"], COUNT().as("per_key")}).join(objects, on)
                             .groupBy(QStringLiteral("some_fkey"))
                             .orderBy(QStringLiteral("some_fkey"), Order::ASC)
                             .execute();
    QVERIFY2(grouped.succeeded(), qPrintable(grouped.error.text()));
    QCOMPARE(grouped.rows.size(), 2);
    QCOMPARE(grouped.rows.at(0).value(QStringLiteral("some_fkey")).toInt(), 1);
    QCOMPARE(grouped.rows.at(0).value(QStringLiteral("per_key")).toInt(), 2);
    QCOMPARE(grouped.rows.at(1).value(QStringLiteral("some_fkey")).toInt(), 2);
    QCOMPARE(grouped.rows.at(1).value(QStringLiteral("per_key")).toInt(), 1);

    const auto counted = query.select(entries, {COUNT(ColumnRef("some_text")).as("total")}).join(objects, on).execute();
    QVERIFY2(counted.succeeded(), qPrintable(counted.error.text()));
    QCOMPARE(counted.rows.size(), 1);
    QCOMPARE(counted.rows.first().value(QStringLiteral("total")).toInt(), 3);
}

void sqlbuilder_unit_test::test_join_without_metadata()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;

    // A closed connection is the probe: nothing is looked up for any projection, so every
    // form compiles a JOIN without a single lookup, and only the execution needs the connection
    const QString name = addConnection(QStringLiteral("metadata_probe"), databaseFile());
    QVERIFY(!name.isEmpty());
    {
        QSqlDatabase db = QSqlDatabase::database(name);
        Query query(db);
        const auto entries = TableRef(SECOND_TABLE);
        const auto objects = TableRef(TARGET_TABLE);
        const auto on = entries["some_fkey"] == objects["_id"];
        const QString from = QStringLiteral(
            "FROM \"other_table\" INNER JOIN \"some_object\" ON `other_table`.`some_fkey` = `some_object`.`_id`;");

        db.close();
        compareStatement(query.select(entries, {entries["some_text"]}).join(objects, on).build(),
                         QStringLiteral("SELECT \"other_table\".\"some_text\" ") + from, {});
        // a string projection stays bare next to a JOIN, strictly quoted: the database resolves the unique name
        compareStatement(query.select(SECOND_TABLE, {"some_text"}).join(objects, on).build(),
                         QStringLiteral("SELECT `some_text` ") + from, {});
        compareStatement(query.selectAll(SECOND_TABLE).join(objects, on).build(),
                         QStringLiteral("SELECT \"other_table\".* ") + from, {});
        const auto executed = query.select(SECOND_TABLE, {"some_text"}).join(objects, on).execute();
        QCOMPARE(executed.status, QSqlBuilder::SelectResult::Status::ConnectionError);
        QVERIFY(executed.rows.isEmpty());
    }
    QSqlDatabase::removeDatabase(name);
}

void sqlbuilder_unit_test::test_structured_join_chain()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    const auto objects = TableRef(TARGET_TABLE).as("obj");
    const auto entries = TableRef(SECOND_TABLE).as("e");
    const auto dates = TableRef(THIRD_TABLE).as("d");
    Query query(fixtureDatabase());
    const auto rows = query.select(objects, {ColumnRef("some_text"), dates["some_date"]})
        .where(objects["_id"] == 1)
        .join(entries, (objects["_id"] == entries["some_fkey"]) && (entries["some_text"] != "OT_3"))
        .join(dates, (entries["date_fkey"] == dates["_id"]) && OP::GE(dates["some_date"], "2026-01-02"), Join::LEFT)
        .orderBy(QStringLiteral("some_text"), Order::ASC)
        .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0).value("some_text").toString(), QStringLiteral("OT_1"));
    QVERIFY(rows.at(0).value("some_date").isNull());
    QCOMPARE(rows.at(1).value("some_text").toString(), QStringLiteral("OT_2"));
    QCOMPARE(rows.at(1).value("some_date").toString(), QStringLiteral("2026-01-02"));
}

void sqlbuilder_unit_test::test_structured_self_join()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    QVERIFY(exec(QStringLiteral("CREATE TABLE join_staff (id INTEGER PRIMARY KEY, manager_id INTEGER)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO join_staff VALUES (1, 2), (2, NULL), (3, 2)")));
    const auto staff = TableRef("join_staff");
    const auto employee = staff.as("e");
    const auto manager = staff.as("m");
    Query query(fixtureDatabase());
    const auto rows = query.select(employee, {employee["id"].as("employee_id"), manager["id"].as("manager_id")})
        .join(manager, employee["manager_id"] == manager["id"])
        .where(employee["id"] == 1)
        .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().value("employee_id").toInt(), 1);
    QCOMPARE(rows.first().value("manager_id").toInt(), 2);

    const auto outOfScope = query.select(employee, {employee["id"]})
        .join(manager, staff["manager_id"] == manager["id"])
        .execute().rows;
    QVERIFY(query.hasError());
    QVERIFY(outOfScope.isEmpty());

    const auto duplicate = query.select(employee, {RawSql("e.id"), RawSql("m.id")})
        .join(manager, employee["manager_id"] == manager["id"])
        .execute().rows;
    QVERIFY(query.hasError());
    QVERIFY(duplicate.isEmpty());
    QVERIFY(query.lastError().text().contains(QStringLiteral("Duplicate SELECT result name: id")));
}

void sqlbuilder_unit_test::test_cross_join()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    const auto objects = TableRef(TARGET_TABLE).as("o");
    const auto dates = TableRef(THIRD_TABLE).as("d");
    Query query(fixtureDatabase());
    const auto rows = query.select(objects, {objects["_id"].as("object_id"), dates["_id"].as("date_id")})
        .crossJoin(dates)
        .where(OP::LE(objects["_id"], 2))
        .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QSet<QPair<int, int>> combinations;
    for (const auto& row : rows)
        combinations.insert({row.value("object_id").toInt(), row.value("date_id").toInt()});
    QCOMPARE(rows.size(), 6);
    QCOMPARE(combinations.size(), 6);
}

void sqlbuilder_unit_test::test_right_join()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    qInfo() << "SQLite version for RIGHT JOIN:" << m_sqliteVersion;
    const auto entries = TableRef(SECOND_TABLE).as("e");
    const auto objects = TableRef(TARGET_TABLE).as("o");
    Query query(fixtureDatabase());
    const auto rows = query.select(entries, {entries["some_text"], objects["_id"]})
        .join(objects, entries["some_fkey"] == objects["_id"], Join::RIGHT)
        .where(objects["_id"] == 3)
        .execute().rows;
    if (QVersionNumber::fromString(m_sqliteVersion) < QVersionNumber(3, 39))
    {
        QVERIFY(query.hasError());
        QVERIFY(rows.isEmpty());
        return;
    }
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    QVERIFY(rows.first().value("some_text").isNull());
}

void sqlbuilder_unit_test::test_structured_having()
{
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    const auto entries = TableRef(SECOND_TABLE).as("e");
    Query query(fixtureDatabase());
    const auto rows = query.select(entries, {entries["some_fkey"], RawSql("COUNT(*)").as("total")})
        .groupBy(entries["some_fkey"])
        .having(OP::GE(entries["some_fkey"], 2))
        .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().value("some_fkey").toInt(), 2);
    QCOMPARE(rows.first().value("total").toInt(), 1);
}

void sqlbuilder_unit_test::test_string_terms_are_identifiers()
{
    // Step 4 of #27: a string given to orderBy() or groupBy() is the name of a column, one
    // identifier quoted whole; an expression goes in as RawSql, and having() takes a clause alone
    using namespace QSqlBuilder;
    using SortOrder = Order;
    static_assert(std::is_invocable_v<RvalueSorts, Selector, QString, SortOrder>);
    static_assert(std::is_invocable_v<RvalueSorts, Selector, ColumnRef, SortOrder>);
    static_assert(std::is_invocable_v<RvalueSorts, Selector, RawSql, SortOrder>);
    static_assert(std::is_invocable_v<RvalueGroups, Selector, QString>);
    static_assert(std::is_invocable_v<RvalueGroups, Selector, ColumnRef>);
    static_assert(std::is_invocable_v<RvalueGroups, Selector, RawSql>);
    static_assert(!std::is_invocable_v<RvalueGroups, Selector, Aggregate>);
    static_assert(std::is_invocable_v<RvalueHavings, Selector, OP::Clause>);
    static_assert(!std::is_invocable_v<RvalueHavings, Selector, QString>);

    // Whatever a name reads like, a function call, a sort of its own, an aggregate, a name with
    // a space or a dot in it or a piece of SQL to drop a table, it is the column's own name,
    // quoted whole and qualified like a reference
    const auto users = TableRef(QStringLiteral("users")).as("u");
    compareStatement(Selector(users, {users["id"]})
                         .orderBy(QStringLiteral("LOWER(name)"), Order::ASC)
                         .orderBy(QStringLiteral("name; DROP TABLE users; --"), Order::DESC)
                         .orderBy(QStringLiteral("some name"), Order::ASC)
                         .groupBy(QStringLiteral("na.me"))
                         .build(),
                      QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" GROUP BY \"u\".\"na.me\" "
                                     "ORDER BY \"u\".\"LOWER(name)\" ASC, \"u\".\"name; DROP TABLE users; --\" DESC, "
                                     "\"u\".\"some name\" ASC;"),
                      {});
    compareStatement(Selector(users, {users["id"]})
                         .groupBy(QStringLiteral("x]y"))
                         .orderBy(QStringLiteral("COUNT(*)"), Order::ASC)
                         .orderBy(RawSql(QStringLiteral("1 + 1")), Order::DESC)
                         .build(Dialect::SqlServer),
                      QStringLiteral("SELECT [u].[id] FROM [users] AS [u] GROUP BY [u].[x]]y] "
                                     "ORDER BY [u].[COUNT(*)] ASC, 1 + 1 DESC;"),
                      {});
    // A quote in the name, on the dialect that doubles it
    compareStatement(Selector(users, {users["id"]}).orderBy(QStringLiteral("na\"me"), Order::ASC).build(),
                      QStringLiteral("SELECT \"u\".\"id\" FROM \"users\" AS \"u\" ORDER BY \"u\".\"na\"\"me\" ASC;"), {});
}

void sqlbuilder_unit_test::test_group_order_distinct()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE staff (id INTEGER PRIMARY KEY, role_id INTEGER NOT NULL, "
                                "name TEXT NOT NULL, active INTEGER NOT NULL)")));
    // role 1 three times, two of them active; role 2 three times, two active; role 3 once;
    // the ids out of order, so that nothing in the table order helps a sort
    QVERIFY(exec(QStringLiteral("INSERT INTO staff VALUES "
                                "(5, 2, 'Cy', 0), (1, 1, 'Ann', 1), (4, 2, 'Bob', 1), "
                                "(3, 1, 'Eve', 0), (6, 3, 'Gil', 1), (2, 1, 'Dan', 1), (7, 2, 'Fay', 1)")));

    struct Staff
    {
        explicit Staff(QString alias = {})
            : table(QSqlBuilder::aliased(QStringLiteral("staff"), alias)) {}

        QSqlBuilder::TableRef table;
        QSqlBuilder::Column<qlonglong> id     {table, "id"};
        QSqlBuilder::Column<qlonglong> roleId {table, "role_id"};
        QSqlBuilder::Column<QString>   name   {table, "name"};
        QSqlBuilder::Column<qlonglong> active {table, "active"};

        operator QSqlBuilder::TableRef() const { return table; }
    };
    const Staff s("s");
    const Staff other("o");

    Query query(fixtureDatabase());
    // Each row as the named cells joined by |, the rows by "; ", in the order they come back,
    // after a query that ran; a failed one or a different list is reported with what the
    // database said. Compared as text: a QStringList comparison trips STL4043 on Qt 5.15 with
    // the current MSVC STL
    QString problem;
    const auto rows = [&](Selector selector, const QStringList& keys, const QStringList& expected) {
        const QList<QVariantMap> stored = std::move(selector).execute().rows;
        QStringList got;
        for (const QVariantMap& row : stored)
        {
            QStringList cells;
            for (const QString& key : keys)
                cells.append(row.value(key).toString());
            got.append(cells.join(QLatin1Char('|')));
        }
        const QString shown = got.join(QStringLiteral("; "));
        const QString wanted = expected.join(QStringLiteral("; "));
        if (query.hasError() || shown != wanted)
            problem = QStringLiteral("got %1, expected %2: %3").arg(shown, wanted, query.lastError().text());
        return !query.hasError() && shown == wanted;
    };

    // Sorting with tied primary keys: the role alone does not order the rows, the second term
    // does, in its own direction; one term replacing the other would give another order
    QVERIFY2(rows(query.select(s, {s.roleId, s.name}).orderBy(s.roleId, Order::ASC).orderBy(s.name, Order::DESC),
                  {QStringLiteral("role_id"), QStringLiteral("name")},
                  {QStringLiteral("1|Eve"), QStringLiteral("1|Dan"), QStringLiteral("1|Ann"),
                   QStringLiteral("2|Fay"), QStringLiteral("2|Cy"), QStringLiteral("2|Bob"), QStringLiteral("3|Gil")}),
             qPrintable(problem));
    QVERIFY2(rows(query.select(s, {s.roleId, s.name}).orderBy(s.roleId, Order::ASC).orderBy(s.name, Order::ASC),
                  {QStringLiteral("role_id"), QStringLiteral("name")},
                  {QStringLiteral("1|Ann"), QStringLiteral("1|Dan"), QStringLiteral("1|Eve"),
                   QStringLiteral("2|Bob"), QStringLiteral("2|Cy"), QStringLiteral("2|Fay"), QStringLiteral("3|Gil")}),
             qPrintable(problem));
    // ...a term by its name mixing in, and a page out of the sorted rows
    QVERIFY2(rows(query.select(s, {s.roleId, s.name})
                      .orderBy(s.roleId, Order::ASC)
                      .orderBy(QStringLiteral("name"), Order::DESC)
                      .limit(3)
                      .offset(2),
                  {QStringLiteral("role_id"), QStringLiteral("name")},
                  {QStringLiteral("1|Ann"), QStringLiteral("2|Fay"), QStringLiteral("2|Cy")}),
             qPrintable(problem));

    // Grouping by declared columns: one row per group, counted, in the order asked for
    QVERIFY2(rows(query.select(s, {s.roleId, RawSql("COUNT(*)").as("total")})
                      .groupBy(s.roleId)
                      .orderBy(s.roleId, Order::DESC),
                  {QStringLiteral("role_id"), QStringLiteral("total")},
                  {QStringLiteral("3|1"), QStringLiteral("2|3"), QStringLiteral("1|3")}),
             qPrintable(problem));
    QVERIFY2(rows(query.select(s, {s.roleId, s.active, RawSql("COUNT(*)").as("total")})
                      .groupBy(s.roleId)
                      .groupBy(s.active)
                      .orderBy(s.roleId, Order::DESC)
                      .orderBy(s.active, Order::ASC),
                  {QStringLiteral("role_id"), QStringLiteral("active"), QStringLiteral("total")},
                  {QStringLiteral("3|1|1"), QStringLiteral("2|0|1"), QStringLiteral("2|1|2"),
                   QStringLiteral("1|0|1"), QStringLiteral("1|1|2")}),
             qPrintable(problem));
    // ...with HAVING over a grouped reference; and a bare name qualified, so that an unknown
    // one is the database's error and not a string literal on SQLite
    QVERIFY2(rows(query.select(s, {s.roleId}).groupBy(s.roleId).having(s.roleId >= 2).orderBy(s.roleId, Order::ASC),
                  {QStringLiteral("role_id")}, {QStringLiteral("2"), QStringLiteral("3")}),
             qPrintable(problem));
    const auto unknown = query.select(s, {s.id}).groupBy(ColumnRef("vanished")).execute();
    QVERIFY(!unknown);
    QVERIFY(unknown.rows.isEmpty());
    QVERIFY2(unknown.error.databaseText().contains(QStringLiteral("vanished")),
             qPrintable(unknown.error.text()));

    // Two aliases of one table: grouped and ordered by the references of each. Role 3 has
    // one row and so no pair, and an INNER JOIN gives it no group at all
    QVERIFY2(rows(query.select(s, {s.roleId, RawSql("COUNT(*)").as("pairs")})
                      .join(other, other.roleId == s.roleId && other.id != s.id)
                      .groupBy(s.roleId)
                      .orderBy(s.roleId, Order::ASC),
                  {QStringLiteral("role_id"), QStringLiteral("pairs")},
                  {QStringLiteral("1|6"), QStringLiteral("2|6")}),
             qPrintable(problem));

    // DISTINCT over duplicated inputs, one row per distinct value, and a second call changing nothing
    QVERIFY2(rows(query.select(s, {s.roleId}).orderBy(s.roleId, Order::ASC), {QStringLiteral("role_id")},
                  {QStringLiteral("1"), QStringLiteral("1"), QStringLiteral("1"), QStringLiteral("2"),
                   QStringLiteral("2"), QStringLiteral("2"), QStringLiteral("3")}),
             qPrintable(problem));
    QVERIFY2(rows(query.select(s, {s.roleId}).distinct().orderBy(s.roleId, Order::ASC), {QStringLiteral("role_id")},
                  {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3")}),
             qPrintable(problem));
    QVERIFY2(rows(query.select(s, {s.roleId}).distinct().distinct().orderBy(s.roleId, Order::DESC),
                  {QStringLiteral("role_id")}, {QStringLiteral("3"), QStringLiteral("2"), QStringLiteral("1")}),
             qPrintable(problem));
    QVERIFY2(rows(query.select(s, {s.roleId, s.active})
                      .distinct()
                      .orderBy(s.roleId, Order::ASC)
                      .orderBy(s.active, Order::DESC),
                  {QStringLiteral("role_id"), QStringLiteral("active")},
                  {QStringLiteral("1|1"), QStringLiteral("1|0"), QStringLiteral("2|1"), QStringLiteral("2|0"),
                   QStringLiteral("3|1")}),
             qPrintable(problem));
}

void sqlbuilder_unit_test::test_aggregates()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE payroll (id INTEGER PRIMARY KEY, dept TEXT NOT NULL, salary INTEGER)")));
    // a: one paid and one NULL; b: two paid of two levels and a NULL; c: one paid. The NULLs
    // are what tells COUNT(*) from COUNT(column) and COUNT(DISTINCT column)
    QVERIFY(exec(QStringLiteral("INSERT INTO payroll VALUES "
                                "(1, 'a', 100), (2, 'a', NULL), (3, 'b', 100), "
                                "(4, 'b', 200), (5, 'b', NULL), (6, 'c', 300)")));

    struct Payroll
    {
        explicit Payroll(QString alias = {})
            : table(QSqlBuilder::aliased(QStringLiteral("payroll"), alias)) {}

        QSqlBuilder::TableRef table;
        QSqlBuilder::Column<qlonglong> id     {table, "id"};
        QSqlBuilder::Column<QString>   dept   {table, "dept"};
        QSqlBuilder::Column<qlonglong> salary {table, "salary"};

        operator QSqlBuilder::TableRef() const { return table; }
    };
    const Payroll p("p");
    const Payroll other("o");
    const Payroll plain;

    Query query(fixtureDatabase());
    // Each row as the named cells joined by |, the rows by "; ", in the order they come back,
    // after a query that ran; a NULL is spelled out and a mean shown as a number, whatever type
    // the database hands back. Compared as text: a QStringList comparison trips STL4043 on Qt 5.15
    // with the current MSVC STL
    QString problem;
    const auto rows = [&](Selector selector, const QStringList& keys, const QString& expected) {
        const QList<QVariantMap> stored = std::move(selector).execute().rows;
        QStringList got;
        for (const QVariantMap& row : stored)
        {
            QStringList cells;
            for (const QString& key : keys)
            {
                const QVariant value = row.value(key);
                cells.append(value.isNull() ? QStringLiteral("NULL")
                                            : key == QStringLiteral("mean") ? QString::number(value.toDouble())
                                                                            : value.toString());
            }
            got.append(cells.join(QLatin1Char('|')));
        }
        const QString shown = got.join(QStringLiteral("; "));
        if (query.hasError() || shown != expected)
            problem = QStringLiteral("got %1, expected %2: %3").arg(shown, expected, query.lastError().text());
        return !query.hasError() && shown == expected;
    };
    const auto groups = [&] {
        return query.select(p, {p.dept, COUNT().as("rows"), COUNT(p.salary).as("paid"),
                                COUNT_DISTINCT(p.salary).as("levels"), SUM(p.salary).as("total"),
                                AVG(p.salary).as("mean"), MIN(p.salary).as("low"), MAX(p.salary).as("high")})
            .groupBy(p.dept);
    };
    const QStringList cells{QStringLiteral("dept"), QStringLiteral("rows"), QStringLiteral("paid"),
                            QStringLiteral("levels"), QStringLiteral("total"), QStringLiteral("mean"),
                            QStringLiteral("low"), QStringLiteral("high")};
    const QString a = QStringLiteral("a|2|1|1|100|100|100|100");
    const QString b = QStringLiteral("b|3|2|2|300|150|100|200");
    const QString c = QStringLiteral("c|1|1|1|300|300|300|300");

    // The seven functions over the groups: COUNT(*) the rows, COUNT(column) the non-NULL values,
    // COUNT(DISTINCT column) the distinct ones, the rest over the non-NULL ones
    QVERIFY2(rows(groups().orderBy(p.dept, Order::ASC), cells, a + QStringLiteral("; ") + b + QStringLiteral("; ") + c),
             qPrintable(problem));
    // having() filters the groups: composed, negated, and against the aggregates' own values
    QVERIFY2(rows(groups().having(COUNT() >= 2).orderBy(p.dept, Order::ASC), {"dept"}, QStringLiteral("a; b")),
             qPrintable(problem));
    QVERIFY2(rows(groups().having(AVG(p.salary) > 120).orderBy(p.dept, Order::ASC), {"dept"}, QStringLiteral("b; c")),
             qPrintable(problem));
    QVERIFY2(rows(groups().having(COUNT() >= 2 && AVG(p.salary) > 120 || !(MIN(p.salary) == 100))
                      .orderBy(p.dept, Order::ASC),
                  {"dept"}, QStringLiteral("b; c")), qPrintable(problem));
    // WHERE filters the rows before the grouping, and an aggregate as an ORDER BY term orders the
    // groups, mixed with the terms of #46
    QVERIFY2(rows(query.select(p, {p.dept}).where(p.salary.isNotNull()).groupBy(p.dept).having(COUNT() >= 2),
                  {"dept"}, QStringLiteral("b")), qPrintable(problem));
    QVERIFY2(rows(groups().orderBy(AVG(p.salary), Order::DESC), {"dept"}, QStringLiteral("c; b; a")),
             qPrintable(problem));
    QVERIFY2(rows(query.select(p, {p.dept}).groupBy(p.dept).orderBy(COUNT(), Order::ASC).orderBy(p.dept, Order::DESC),
                  {"dept"}, QStringLiteral("c; a; b")), qPrintable(problem));
    // without an alias the driver names the column, and the value is there all the same
    {
        const QList<QVariantMap> stored = query.select(p, {COUNT(), SUM(p.salary)}).execute().rows;
        QVERIFY2(!query.hasError() && stored.size() == 1 && stored.first().size() == 2,
                 qPrintable(query.lastError().text()));
        QList<qlonglong> values;
        for (const QVariant& value : stored.first())
            values.append(value.toLongLong());
        QVERIFY2(values.size() == 2 && values.contains(6) && values.contains(700),
                 qPrintable(QStringLiteral("got %1").arg(QString::number(values.value(0)) + QStringLiteral(", ")
                                                        + QString::number(values.value(1)))));
    }

    // An aggregate predicate is for having(): a WHERE, an ON predicate, an UPDATE and a DELETE
    // refuse it at build time, and the data stays as it was
    const auto intact = [&] {
        const QList<QVariantMap> stored = query.select(p, {COUNT().as("rows"), SUM(p.salary).as("total")}).execute().rows;
        return !query.hasError() && stored.size() == 1
            && stored.first().value(QStringLiteral("rows")).toLongLong() == 6
            && stored.first().value(QStringLiteral("total")).toLongLong() == 700;
    };
    QVERIFY(intact());
    const auto inWhere = query.select(p, {p.dept}).where(COUNT() > 1).execute();
    QCOMPARE(inWhere.status, QSqlBuilder::SelectResult::Status::CompileError);
    QVERIFY(inWhere.rows.isEmpty());
    QVERIFY2(inWhere.error.databaseText().contains(QStringLiteral("having()")),
             qPrintable(inWhere.error.text()));
    const auto inJoin = query.select(p, {p.dept}).join(other, other.dept == p.dept && COUNT() > 1).execute();
    QCOMPARE(inJoin.status, QSqlBuilder::SelectResult::Status::CompileError);
    QVERIFY(inJoin.rows.isEmpty());
    QVERIFY2(inJoin.error.databaseText().contains(QStringLiteral("JOIN ON")),
             qPrintable(inJoin.error.text()));
    const auto updated = query.update(plain).set(plain.salary, 0).where(COUNT() > 1).execute();
    QVERIFY2(updated.status == ExecutionResult::Status::CompileError && updated.rowsAffected == -1
                 && updated.error.databaseText().contains(QStringLiteral("an UPDATE")),
             qPrintable(updated.error.text()));
    const auto removed = query.deleteFrom(plain).where(plain.id == 1 || MAX(plain.salary) > 0).execute();
    QVERIFY2(removed.status == ExecutionResult::Status::CompileError && removed.rowsAffected == -1
                 && removed.error.databaseText().contains(QStringLiteral("a DELETE")),
             qPrintable(removed.error.text()));
    QVERIFY(intact());
    // ...and the same aggregate in having() runs
    QVERIFY2(rows(query.select(p, {p.dept}).groupBy(p.dept).having(COUNT() > 1), {"dept"}, QStringLiteral("a; b")),
             qPrintable(problem));
}

void sqlbuilder_unit_test::test_declared_columns()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, "
                                "role_id INTEGER, active INTEGER)")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE roles (id INTEGER PRIMARY KEY, title TEXT NOT NULL)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO roles VALUES (1, 'admin'), (2, 'dev')")));
    QVERIFY(exec(QStringLiteral("INSERT INTO users VALUES (101, 'Ann', 1, 1), (102, 'Bob', 2, 0), "
                                "(103, 'Cy', 2, 1)")));

    Query query(fixtureDatabase());
    const Users u("u");
    const Roles r("r");
    const auto rows = query.select(u, {u.id, u.name.as("user_name"), r.title})
                          .join(r, u.roleId == r.id)
                          .where(u.active == true && u.id.in({101, 103}))
                          .orderBy(QStringLiteral("user_name"), Order::ASC)
                          .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.first().value(QStringLiteral("user_name")).toString(), QStringLiteral("Ann"));
    QCOMPARE(rows.last().value(QStringLiteral("user_name")).toString(), QStringLiteral("Cy"));
    QCOMPARE(rows.last().value(QStringLiteral("title")).toString(), QStringLiteral("dev"));

    // the database still validates the names: a column the schema does not have
    struct Ghost
    {
        explicit Ghost(QString alias = {})
            : table(QSqlBuilder::aliased(QStringLiteral("users"), alias)) {}

        QSqlBuilder::TableRef table;
        QSqlBuilder::Column<qlonglong> vanished {table, "vanished"};
    };
    const Ghost ghost("g");
    const auto unknown = query.select(ghost.table, {ghost.vanished}).execute();
    QVERIFY(!unknown);
    QVERIFY(unknown.rows.isEmpty());
    QVERIFY2(unknown.error.databaseText().contains(QStringLiteral("vanished")),
             qPrintable(unknown.error.text()));
}

void sqlbuilder_unit_test::test_everyday_predicates()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE people (id INTEGER PRIMARY KEY, name TEXT NOT NULL, email TEXT, "
                                "age INTEGER, role_id INTEGER, active INTEGER)")));
    // ages 17 and 66 just outside 18..65 and two on its bounds; a NULL email, age and role
    QVERIFY(exec(QStringLiteral("INSERT INTO people VALUES "
                                "(1, 'Alex O''Brien', 'alex@example.com', 17, 1, 1), "
                                "(2, 'Alexandra', 'alexandra@example.com', 18, 7, 1), "
                                "(3, 'Alexander', NULL, 65, 3, 0), "
                                "(4, 'Alexei', 'alexei@example.com', 66, 4, 1), "
                                "(5, 'O''Brien', 'obrien@example.com', 99, NULL, 0), "
                                "(6, 'alexa', NULL, NULL, 5, 1)")));

    Query query(fixtureDatabase());
    const People u("u");

    // The ids a predicate selects, in id order, after a query that ran; a failed one or a
    // different set is reported with what the database said. Compared as text: a
    // QStringList comparison trips STL4043 on Qt 5.15 with the current MSVC STL
    QString problem;
    const auto selects = [&](OP::Clause clause, const QStringList& expected) {
        const QList<QVariantMap> rows = query.select(u, {u.id})
                                      .where(std::move(clause))
                                      .orderBy(QStringLiteral("id"), Order::ASC)
                                      .execute().rows;
        QStringList ids;
        for (const QVariantMap& row : rows)
            ids.append(row.value(QStringLiteral("id")).toString());
        const QString selected = ids.join(QStringLiteral(", "));
        const QString wanted = expected.join(QStringLiteral(", "));
        if (query.hasError() || selected != wanted)
            problem = QStringLiteral("selected %1, expected %2: %3").arg(selected, wanted, query.lastError().text());
        return !query.hasError() && selected == wanted;
    };

    // LIKE binds the pattern as given: an apostrophe in it is data, and the wildcards are the
    // caller's. The case rule is the database's, not the library's: SQLite folds ASCII case in
    // LIKE, which is why 'alexa' is among the rows here, PostgreSQL does not, and SQL Server
    // goes by its collation
    QVERIFY2(selects(u.name.like("Alex%"), {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
                                            QStringLiteral("4"), QStringLiteral("6")}),
             qPrintable(problem));
    QVERIFY2(selects(u.name.like("O'B%"), {QStringLiteral("5")}), qPrintable(problem));
    QVERIFY2(selects(u.name.like("Alexand_a"), {QStringLiteral("2")}), qPrintable(problem));
    QVERIFY2(selects(u.name.like("Alex%r"), {QStringLiteral("3")}), qPrintable(problem));
    QVERIFY2(selects(u.name.like("Alexander"), {QStringLiteral("3")}), qPrintable(problem));
    // ...and a NULL pattern, like a NULL operand of any comparison, selects nothing
    QVERIFY2(selects(OP::LIKE(u.table["name"], typedNullString()), QStringList()), qPrintable(problem));

    // BETWEEN is inclusive at both bounds, and a NULL column value is in no range and
    // outside none
    QVERIFY2(selects(u.age.between(18, 65), {QStringLiteral("2"), QStringLiteral("3")}), qPrintable(problem));
    QVERIFY2(selects(u.age.between(17, 66), {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
                                             QStringLiteral("4")}), qPrintable(problem));
    QVERIFY2(selects(u.id.between(3, 3), {QStringLiteral("3")}), qPrintable(problem));
    QVERIFY2(selects(!u.age.between(18, 65), {QStringLiteral("1"), QStringLiteral("4"), QStringLiteral("5")}),
             qPrintable(problem));
    QVERIFY2(selects(OP::BETWEEN(u.table["age"], typedNullLongLong(), 65), QStringList()), qPrintable(problem));

    // NOT IN is the negated IN, and an empty one is true for every row, a NULL too. A match
    // wins over a NULL in the list; without one, IN and NOT IN are both unknown, so a NULL in
    // the column or in the list selects nothing through either
    QVERIFY2(selects(u.roleId.notIn({1, 2, 3}), {QStringLiteral("2"), QStringLiteral("4"), QStringLiteral("6")}),
             qPrintable(problem));
    QVERIFY2(selects(u.roleId.in({1, 2, 3}), {QStringLiteral("1"), QStringLiteral("3")}), qPrintable(problem));
    QVERIFY2(selects(u.roleId.notIn({}), {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
                                          QStringLiteral("4"), QStringLiteral("5"), QStringLiteral("6")}),
             qPrintable(problem));
    QVERIFY2(selects(u.roleId.in({}), QStringList()), qPrintable(problem));
    QVERIFY2(selects(OP::NOT_IN(u.table["role_id"], QVariantList{qlonglong(1), typedNullLongLong()}),
                     QStringList()), qPrintable(problem));
    QVERIFY2(selects(OP::IN(u.table["role_id"], QVariantList{qlonglong(4), typedNullLongLong()}),
                     {QStringLiteral("4")}), qPrintable(problem));
    QVERIFY2(selects(u.name.notIn({"Ann", QString("Alexandra")}),
                     {QStringLiteral("1"), QStringLiteral("3"), QStringLiteral("4"), QStringLiteral("5"),
                      QStringLiteral("6")}), qPrintable(problem));
    QVERIFY2(selects(u.name.notIn({}), {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
                                        QStringLiteral("4"), QStringLiteral("5"), QStringLiteral("6")}),
             qPrintable(problem));

    // IS NOT NULL is the negated IS NULL
    QVERIFY2(selects(u.email.isNotNull(), {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("4"),
                                           QStringLiteral("5")}), qPrintable(problem));
    QVERIFY2(selects(u.email.isNull(), {QStringLiteral("3"), QStringLiteral("6")}), qPrintable(problem));

    // The four together, each binding in its place. The pattern and the bounds being of
    // different types, one bound where another goes is no match at all: the first two alone
    // select two rows only with the pattern and the bounds where they belong
    QVERIFY2(selects(u.name.like("Alex%") && u.age.between(18, 65),
                     {QStringLiteral("2"), QStringLiteral("3")}), qPrintable(problem));
    QVERIFY2(selects(u.name.like("Alex%") && u.age.between(18, 65) && u.roleId.notIn({1, 2, 3})
                     && u.email.isNotNull(),
                     {QStringLiteral("2")}), qPrintable(problem));
    // ...with a negated LIKE alongside, which lets the same row through
    QVERIFY2(selects(!u.name.like("Zed%") && u.name.like("Alex%") && u.age.between(18, 65)
                     && u.roleId.notIn({1, 2, 3}) && u.email.isNotNull(),
                     {QStringLiteral("2")}), qPrintable(problem));

    // Through the writes: SET binds before a WHERE of two bounds, and the clause selects
    // what is written
    const People p;
    const auto updated = query.update(p).set(p.age, 30).where(p.age.between(66, 70)).execute();
    QVERIFY2(updated.succeeded(), qPrintable(updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);
    QVERIFY2(selects(u.id == 4 && u.age == 30, {QStringLiteral("4")}), qPrintable(problem));
    const auto removed = query.deleteFrom(p).where(p.name.like("O'B%")).execute();
    QVERIFY2(removed.succeeded(), qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    QVERIFY2(selects(u.id == 5, QStringList()), qPrintable(problem));
}

void sqlbuilder_unit_test::test_typed_writes()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE members (id INTEGER PRIMARY KEY, name TEXT NOT NULL, "
                                "role_id INTEGER, active INTEGER, note TEXT)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO members VALUES (1, 'Ann', 10, 1, 'a'), (2, 'Bob', 20, 0, 'b'), "
                                "(3, 'Cy', 30, 1, NULL)")));

    Query query(fixtureDatabase());
    const Members m;
    const Members other("o");

    // The table as text, a NULL spelled out, row by row in id order
    const auto table = [&] {
        QStringList rows;
        const auto stored = query.select(QStringLiteral("members"), {"id", "name", "role_id", "active", "note"})
                                 .orderBy(QStringLiteral("id"), Order::ASC)
                                 .execute().rows;
        for (const auto& row : stored)
        {
            QStringList fields;
            for (const char* column : {"id", "name", "role_id", "active", "note"})
            {
                const QVariant value = row.value(QLatin1String(column));
                fields.append(value.isNull() ? QStringLiteral("NULL") : value.toString());
            }
            rows.append(fields.join(QLatin1Char('|')));
        }
        return rows;
    };
    // A refused write stops at the build: nothing reaches the driver and the message says why
    const auto refusedWrite = [](const QSqlBuilder::ExecutionResult& result, const QString& expected) {
        return result.status == QSqlBuilder::ExecutionResult::Status::CompileError
            && result.rowsAffected == -1 && result.error.type() == QSqlError::StatementError
            && result.error.databaseText().contains(expected);
    };
    QCOMPARE(table(), (QStringList{"1|Ann|10|1|a", "2|Bob|20|0|b", "3|Cy|30|1|NULL"}));

    // The README shape, on the connection's dialect: the SET order and the bindings of the
    // offline build, the WHERE in SQLite's strict quoting
    auto rename = query.update(m).set(m.name, "Alice").set(m.active, true).set(m.roleId, sqlNull).where(m.id == 2);
    const auto compiled = rename.build();
    const auto* built = std::get_if<CompiledQuery>(&compiled);
    QVERIFY(built);
    QCOMPARE(built->sql(), QStringLiteral("UPDATE \"members\" SET \"name\" = ?, \"active\" = ?, \"role_id\" = ? "
                                          "WHERE `members`.`id` = ?;"));
    QCOMPARE(built->bindings().size(), 4);
    QCOMPARE(built->bindings().at(0).userType(), QVariant(QString()).userType());
    QCOMPARE(built->bindings().at(1).userType(), QVariant(bool()).userType());
    QCOMPARE(built->bindings().at(2).userType(), QVariant::fromValue(qlonglong{}).userType());
    QVERIFY(built->bindings().at(2).isNull());
    QCOMPARE(built->bindings().at(3).userType(), QVariant::fromValue(qlonglong{}).userType());
    const auto renamed = std::move(rename).execute();
    QVERIFY2(renamed.succeeded(), qPrintable(renamed.error.text()));
    QCOMPARE(renamed.rowsAffected, 1);
    QVERIFY(!query.hasError());
    QCOMPARE(table(), (QStringList{"1|Ann|10|1|a", "2|Alice|NULL|1|b", "3|Cy|30|1|NULL"}));

    // A widened integer and a dynamic reference under a compound WHERE: row 3 alone
    // matches, and the NULL role of row 2 matches nothing, as SQL has it
    const auto retitled = query.update(m)
                              .set(m.roleId, 7)
                              .set(m.table["note"], QVariant(QStringLiteral("retitled")))
                              .where(m.roleId > 15 && m.active == true)
                              .execute();
    QVERIFY2(retitled.succeeded(), qPrintable(retitled.error.text()));
    QCOMPARE(retitled.rowsAffected, 1);
    QCOMPARE(table(), (QStringList{"1|Ann|10|1|a", "2|Alice|NULL|1|b", "3|Cy|7|1|retitled"}));

    // NOT NULL is the database's call: the typed NULL reaches it and comes back as its error
    const auto nullName = query.update(m).set(m.name, sqlNull).where(m.id == 1).execute();
    QCOMPARE(nullName.status, ExecutionResult::Status::ExecError);
    QVERIFY2(nullName.error.databaseText().contains(QStringLiteral("NOT NULL")), qPrintable(nullName.error.text()));

    // DELETE by a typed predicate
    const auto removed = query.deleteFrom(m).where(m.name == QStringLiteral("Alice")).execute();
    QVERIFY2(removed.succeeded(), qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    QCOMPARE(table(), (QStringList{"1|Ann|10|1|a", "3|Cy|7|1|retitled"}));

    // What the build refuses leaves the data intact: each stops before the driver
    const QStringList before = table();
    auto aliased = query.update(Members("m")).set(m.name, "Ghost").where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(aliased).execute(), QStringLiteral("aliased")), qPrintable(query.lastError().text()));
    auto foreign = query.update(m).set(other.name, "Ghost").where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(foreign).execute(), QStringLiteral("another table reference")),
             qPrintable(query.lastError().text()));
    auto twice = query.update(m).set(m.name, "Ghost").set(m.name, "Twice").where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(twice).execute(), QStringLiteral("Duplicate SET column: name")),
             qPrintable(query.lastError().text()));
    auto nothing = query.update(m).where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(nothing).execute(), QStringLiteral("at least one set()")),
             qPrintable(query.lastError().text()));
    auto unguarded = query.update(m).set(m.name, "Ghost");
    QVERIFY2(refusedWrite(std::move(unguarded).execute(), QStringLiteral("without where()")),
             qPrintable(query.lastError().text()));
    auto purge = query.deleteFrom(m);
    QVERIFY2(refusedWrite(std::move(purge).execute(), QStringLiteral("without where()")),
             qPrintable(query.lastError().text()));
    auto purgeAliased = query.deleteFrom(Members("m")).allRows();
    QVERIFY2(refusedWrite(std::move(purgeAliased).execute(), QStringLiteral("aliased")),
             qPrintable(query.lastError().text()));
    // an alias that spells the target's own name is another reference, typed or dynamic
    auto disguisedTyped = query.update(m).set(Members("members").name, "Ghost").where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(disguisedTyped).execute(), QStringLiteral("another table reference")),
             qPrintable(query.lastError().text()));
    auto disguisedDynamic = query.update(m).set(TableRef("roles").as("members")["name"], "Ghost").where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(disguisedDynamic).execute(), QStringLiteral("another table reference")),
             qPrintable(query.lastError().text()));
    // the same SQLite column under another case of its ASCII letters: SQLite would take the
    // second value for the first column in silence
    auto otherCase = query.update(m).set(m.name, "Ghost").set(m.table["NAME"], "Twice").where(m.id == 1);
    QVERIFY2(refusedWrite(std::move(otherCase).execute(), QStringLiteral("Duplicate SET column: NAME")),
             qPrintable(query.lastError().text()));
    QVERIFY2(refusedWrite(query.update(m).set(m.name, "Ghost").execute(), QStringLiteral("without where()")),
             qPrintable(query.lastError().text()));
    QCOMPARE(table(), before);

    // ...and inside a transaction a refused write is a failure like any other
    const auto tx = query.transact([&] {
        const auto renamed = query.update(m).set(m.name, "Ghost").where(m.id == 1).execute();
        QVERIFY(renamed.succeeded());
        const auto unconditional = query.deleteFrom(m).execute();
        QVERIFY(refusedWrite(unconditional, QStringLiteral("without where()")));
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(table(), before);

    // The explicit full-table forms
    const auto all = query.update(m).set(m.active, false).allRows().execute();
    QVERIFY2(all.succeeded(), qPrintable(all.error.text()));
    QCOMPARE(all.rowsAffected, 2);
    QCOMPARE(table(), (QStringList{"1|Ann|10|0|a", "3|Cy|7|0|retitled"}));
    const auto purged = query.deleteFrom(m).allRows().execute();
    QVERIFY2(purged, qPrintable(purged.error.text()));
    QCOMPARE(purged.rowsAffected, 2);
    QCOMPARE(table(), QStringList());
}

void sqlbuilder_unit_test::test_typed_insert()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE accounts (id INTEGER PRIMARY KEY AUTOINCREMENT, "
                                "name TEXT NOT NULL, role_id INTEGER, active INTEGER)")));

    Query query(fixtureDatabase());
    const Accounts a;
    const Roles r;

    // The table as text, in id order, a NULL spelled out
    const auto table = [&] {
        QStringList rows;
        const auto stored = query.select(QStringLiteral("accounts"), {"id", "name", "role_id", "active"})
                                 .orderBy(QStringLiteral("id"), Order::ASC)
                                 .execute().rows;
        for (const QVariantMap& row : stored)
        {
            const QVariantMap fields = row;
            const auto cell = [&fields](const QString& column, auto show) {
                const QVariant value = fields.value(column);
                return value.isNull() ? QStringLiteral("NULL") : show(value);
            };
            rows.append(QStringLiteral("%1|%2|%3|%4").arg(
                cell(QStringLiteral("id"), [](const QVariant& value) { return QString::number(value.toInt()); }),
                cell(QStringLiteral("name"), [](const QVariant& value) { return value.toString(); }),
                cell(QStringLiteral("role_id"), [](const QVariant& value) { return QString::number(value.toLongLong()); }),
                cell(QStringLiteral("active"), [](const QVariant& value) { return QString::number(value.toBool()); })));
        }
        return rows;
    };
    QCOMPARE(table(), QStringList());

    // The README shape on the connection's dialect: a plain row, then a bulk one with a
    // widened integer and a typed NULL
    auto built = query.insert(a, a.name, a.active, a.roleId).values("Ann", true, 7);
    compareStatement(built.build(), QStringLiteral(
        "INSERT INTO \"accounts\" (\"name\", \"active\", \"role_id\") VALUES (?, ?, ?);"),
        {QStringLiteral("Ann"), true, QVariant::fromValue(qlonglong{7})});
    const auto first = std::move(built).execute();
    QVERIFY2(first.succeeded(), qPrintable(first.error.text()));
    QCOMPARE(first.rowsAffected, 1);
    QVERIFY(first.rows.isEmpty());
    const auto bulk = query.insert(a, a.name, a.active, a.roleId)
                          .values("Bob", false, sqlNull)
                          .values("Cy", true, 9)
                          .execute();
    QVERIFY2(bulk.succeeded(), qPrintable(bulk.error.text()));
    QCOMPARE(bulk.rowsAffected, 2);
    QCOMPARE(table(), (QStringList{"1|Ann|7|1", "2|Bob|NULL|0", "3|Cy|9|1"}));

    // NOT NULL is the database's call: the typed NULL reaches it and comes back as its error
    const auto nullName = query.insert(a, a.name, a.active).values(sqlNull, true).execute();
    QCOMPARE(nullName.status, ExecutionResult::Status::ExecError);
    QVERIFY2(nullName.error.databaseText().contains(QStringLiteral("NOT NULL")), qPrintable(nullName.error.text()));
    QCOMPARE(table().count(), 3);

    // returning(): the rows keyed by the requested names, found by value and by key
    auto returned = query.insert(a, a.name, a.active, a.roleId).values("Dee", true, sqlNull).returning({a.id, a.name});
    if (!m_returningSupported)
    {
        QVERIFY(std::holds_alternative<CompileError>(returned.build()));
    }
    else
    {
        const auto result = std::move(returned).execute();
        QVERIFY2(result.succeeded(), qPrintable(result.error.text()));
        QCOMPARE(result.rows.size(), 1);
        QCOMPARE(result.rows.constFirst().value(QStringLiteral("name")).toString(), QStringLiteral("Dee"));
        const QList<QVariantMap> dee = query.select(QStringLiteral("accounts"), {"id"}).where(OP::EQ(QStringLiteral("name"), QStringLiteral("Dee"))).execute().rows;
        QCOMPARE(dee.size(), 1);
        QCOMPARE(result.rows.constFirst().value(QStringLiteral("id")).toLongLong(),
                 dee.constFirst().value(QStringLiteral("id")).toLongLong());
    }

    // The legacy form still resolves beside the template: a braced list, a named list, and on
    // either Qt a QList<QString>, which is a QStringList on Qt 6 and converts to one on Qt 5
    QStringList fields{"name", "active"};
    QVERIFY(query.insert(QStringLiteral("accounts"), fields).values({QStringLiteral("Hank"), true}).execute());
    QVERIFY(query.insert(QStringLiteral("accounts"), {"name"}).values({QStringLiteral("Ivy")}).execute());
    QList<QString> list{"name", "active"};
    auto fromList = query.insert(QStringLiteral("accounts"), list).values({QStringLiteral("Gus"), false});
    compareStatement(fromList.build(), QStringLiteral("INSERT INTO \"accounts\" (\"name\", \"active\") VALUES (?, ?);"),
                     {QStringLiteral("Gus"), false});
    QVERIFY(std::move(fromList).execute());
    const QList<QString> constList{"name"};
    QVERIFY(query.insert(QStringLiteral("accounts"), constList).values({QStringLiteral("Hal")}).execute());
    QCOMPARE(table().count(), m_returningSupported ? 8 : 7);

    // A builder retained from a temporary Query outlives it: the statement keeps the context
    auto pending = Query(fixtureDatabase()).insert(a, a.name, a.active).values("Eve", true);
    const auto eve = std::move(pending).execute();
    QVERIFY2(eve.succeeded(), qPrintable(eve.error.text()));
    QCOMPARE(query.select(QStringLiteral("accounts"), {"id"}).where(OP::EQ(QStringLiteral("name"), QStringLiteral("Eve"))).execute().rows.count(), 1);

    // What the build refuses leaves the data intact
    const QStringList before = table();
    auto aliased = query.insert(Accounts("a"), a.name).values("Ghost");
    QVERIFY2(refusedInsert(aliased, QStringLiteral("aliased")), qPrintable(query.lastError().text()));
    auto foreign = query.insert(a, r.title).values("Ghost");
    QVERIFY2(refusedInsert(foreign, QStringLiteral("another table reference")), qPrintable(query.lastError().text()));
    auto disguised = query.insert(a, Roles("accounts").title).values("Ghost");
    QVERIFY2(refusedInsert(disguised, QStringLiteral("another table reference")), qPrintable(query.lastError().text()));
    auto twice = query.insert(a, a.name, a.name).values("Ghost", "Twice");
    QVERIFY2(refusedInsert(twice, QStringLiteral("Duplicate INSERT column: name")), qPrintable(query.lastError().text()));
    const Column<QString> upper(a.table, "NAME");
    auto otherCase = query.insert(a, a.name, upper).values("Ghost", "Twice");
    QVERIFY2(refusedInsert(otherCase, QStringLiteral("Duplicate INSERT column: NAME")), qPrintable(query.lastError().text()));
    auto returnsForeign = query.insert(a, a.name).values("Ghost").returning({a.id, r.title});
    auto returnsNothing = query.insert(a, a.name).values("Ghost").returning({});
    if (m_returningSupported)
    {
        QVERIFY2(refusedInsert(returnsForeign, QStringLiteral("another table reference")), qPrintable(query.lastError().text()));
        QVERIFY2(refusedInsert(returnsNothing, QStringLiteral("returning() requires at least one column")),
                 qPrintable(query.lastError().text()));
    }
    // ...where the engine cannot return columns at all, that is what the build says first
    else
    {
        QVERIFY2(refusedInsert(returnsForeign, QStringLiteral("3.35")), qPrintable(query.lastError().text()));
        QVERIFY2(refusedInsert(returnsNothing, QStringLiteral("3.35")), qPrintable(query.lastError().text()));
    }
    QCOMPARE(table(), before);

    // ...and inside a transaction a refused insert is a failure like any other
    const auto tx = query.transact([&] {
        QVERIFY(query.insert(a, a.name).values("Ghost").execute());
        auto repeat = query.insert(a, a.name, a.name).values("Ghost", "Twice");
        QVERIFY(refusedInsert(repeat, QStringLiteral("Duplicate INSERT column: name")));
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(table(), before);
}

void sqlbuilder_unit_test::test_dynamic_insert()
{
    using namespace QSqlBuilder;
    using QSqlBuilderInternal::Rejected;

    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, const char*, QStringList>, Inserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, QString, QList<QString>>, Inserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, Users, QList<ColumnRef>>, Inserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Inserts, Query, Users, Column<QString>, Column<qlonglong>>,
                                 TypedInserter<QString, qlonglong>>);
    static_assert(std::is_same_v<std::invoke_result_t<Values, TypedInserter<QString, qlonglong>, int, const char*>,
                                 Rejected>);

    SKIP_WITHOUT_SQLITE();
    QVERIFY(exec(QStringLiteral("CREATE TABLE dynamic_users (id INTEGER PRIMARY KEY, name TEXT, age INTEGER)")));
    const Query query(fixtureDatabase());
    const TableRef table("dynamic_users");
    const QString name = QStringLiteral("dynamic_users");
    const QStringList names{"name", "age"};
    const QList<ColumnRef> columns{table["name"], table["age"]};
    const QVariantList first{QStringLiteral("Alice"), 25};
    const QVariantList second{QStringLiteral("Bob"), 30};

    auto insert = query.insert(name, names).values(first).values(second);
    const QVariantList bindings{first.at(0), first.at(1), second.at(0), second.at(1)};
    compareStatement(insert.build(), QStringLiteral(
        "INSERT INTO \"dynamic_users\" (\"name\", \"age\") VALUES (?, ?), (?, ?);"), bindings);
    const auto plain = std::move(insert).execute();
    QVERIFY2(plain, qPrintable(plain.error.text()));
    QCOMPARE(plain.rowsAffected, 2);
    QVERIFY(plain.rows.isEmpty());

    const Users u;
    static_assert(std::is_same_v<decltype(query.insert(u, {u.name, u.roleId})), Inserter>);
    compareStatement(query.insert(u, {u.name, u.roleId}).values({17, "text"}).build(Dialect::PostgreSQL),
                     QStringLiteral("INSERT INTO \"users\" (\"name\", \"role_id\") VALUES (?, ?);"),
                     {17, QStringLiteral("text")});

    const QList<ColumnRef> returnedColumns{table["id"], table["name"]};
    const auto returned = [&] {
        return query.insert(table, columns).values(first).values(second).returning(returnedColumns);
    };
    compareStatement(returned().build(Dialect::PostgreSQL), QStringLiteral(
        "INSERT INTO \"dynamic_users\" (\"name\", \"age\") VALUES (?, ?), (?, ?) RETURNING \"id\", \"name\";"), bindings);
    compareStatement(returned().build(Dialect::SQLite), QStringLiteral(
        "INSERT INTO \"dynamic_users\" (\"name\", \"age\") VALUES (?, ?), (?, ?) RETURNING `id`, `name`;"), bindings);
    compareStatement(returned().build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [dynamic_users] ([name], [age]) OUTPUT INSERTED.[id], INSERTED.[name] VALUES (?, ?), (?, ?);"),
        bindings);
    const QStringList returnedNames{"id"};
    const QString returnedName = returnedNames.first();
    compareStatement(query.insert("dynamic_users", {"name", "age"}).values(first)
                         .returning(returnedNames).build(Dialect::PostgreSQL),
                     QStringLiteral("INSERT INTO \"dynamic_users\" (\"name\", \"age\") VALUES (?, ?) RETURNING \"id\";"),
                     first);
    auto one = query.insert("dynamic_users", {"name", "age"}).values(first).returning({"id"});
    static_assert(std::is_same_v<decltype(std::declval<RowInserter>().returning({returnedName})),
                                 RowInserter>);
    compareStatement(one.build(Dialect::PostgreSQL),
                     QStringLiteral("INSERT INTO \"dynamic_users\" (\"name\", \"age\") VALUES (?, ?) RETURNING \"id\";"),
                     first);

    const auto rejects = [](const auto& builder) {
        return std::holds_alternative<CompileError>(builder.build(Dialect::PostgreSQL));
    };
    QVERIFY(rejects(query.insert(table, {}).values({})));
    QVERIFY(rejects(query.insert("dynamic_users", {}).values({})));
    QVERIFY(rejects(query.insert(table, columns).values(first).values({1})));
    QVERIFY(rejects(query.insert(table.as("u"), columns).values(first)));
    QVERIFY(rejects(query.insert(table, {table["name"], table["name"]}).values(first)));
    QVERIFY(rejects(query.insert(table, {u.name, table["age"]}).values(first)));
    QVERIFY(rejects(query.insert(table, columns).values(first).returning({})));
    QVERIFY(rejects(query.insert(table, columns).values(first).returning({u.id})));
    QVERIFY(rejects(query.insert(table, columns).values(first).returning({table["id"], table["id"]})));

    if (m_returningSupported)
    {
        const auto single = std::move(one).execute();
        QVERIFY2(single, qPrintable(single.error.text()));
        QCOMPARE(single.rows.size(), 1);
        const auto result = returned().execute();
        QVERIFY2(result, qPrintable(result.error.text()));
        QCOMPARE(result.rows.size(), 2);
        QCOMPARE(result.rows.at(0).value("name").toString(), QStringLiteral("Alice"));
        QCOMPARE(result.rows.at(1).value("name").toString(), QStringLiteral("Bob"));
        QVERIFY(result.rows.at(0).value("id").toInt() > 0);
    }
}

void sqlbuilder_unit_test::test_select_all_with_joins()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();
    QVERIFY(exec(QStringLiteral("CREATE TABLE all_users (id INTEGER, name TEXT)")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE all_roles (id INTEGER, name TEXT, grade INTEGER)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO all_users VALUES (7, 'Alice'), (8, 'Bob')")));
    QVERIFY(exec(QStringLiteral("INSERT INTO all_roles VALUES (7, 'Admin', 42)")));

    const Query query(fixtureDatabase());
    const auto users = TableRef::qualified({"main", "all_users"});
    const auto roles = TableRef::qualified({"main", "all_roles"});
    const auto u = users.as("u with spaces");
    const auto r = roles.as("r");
    const auto joined = [&] {
        return query.selectAll(u).join(r, u["id"] == r["id"]).where(u["name"] == "Alice");
    };
    compareStatement(joined().build(Dialect::PostgreSQL), QStringLiteral(
        "SELECT \"u with spaces\".* FROM \"main\".\"all_users\" AS \"u with spaces\" "
        "INNER JOIN \"main\".\"all_roles\" AS \"r\" ON \"u with spaces\".\"id\" = \"r\".\"id\" "
        "WHERE \"u with spaces\".\"name\" = ?;"), {QStringLiteral("Alice")});
    compareStatement(joined().build(Dialect::SqlServer), QStringLiteral(
        "SELECT [u with spaces].* FROM [main].[all_users] AS [u with spaces] "
        "INNER JOIN [main].[all_roles] AS [r] ON [u with spaces].[id] = [r].[id] "
        "WHERE [u with spaces].[name] = ?;"), {QStringLiteral("Alice")});

    const QVariantMap expected{{"id", 7}, {"name", QStringLiteral("Alice")}};
    const auto checkRows = [&](const QList<QVariantMap>& rows) {
        QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first(), expected);
    };
    checkRows(joined().execute().rows);
    checkRows(query.selectAll(users).join(roles, users["id"] == roles["id"]).execute().rows);

    const QString table = QStringLiteral("all_users");
    compareStatement(query.selectAll(table).build(), QStringLiteral("SELECT \"all_users\".* FROM \"all_users\";"), {});
    compareStatement(query.selectAll("all_users").build(),
                     QStringLiteral("SELECT \"all_users\".* FROM \"all_users\";"), {});
    const Users declared;
    compareStatement(query.selectAll(declared).build(), QStringLiteral("SELECT \"users\".* FROM \"users\";"), {});
    QVERIFY(std::holds_alternative<CompileError>(query.selectAll(TableRef::qualified({})).build()));
}

void sqlbuilder_unit_test::test_select_all_ambiguous_qualifier()
{
    using namespace QSqlBuilder;
    SKIP_WITHOUT_SQLITE();
    QVERIFY(exec(QStringLiteral("ATTACH DATABASE ':memory:' AS aux")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE main.wildcard_users (main_id INTEGER, main_name TEXT)")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE aux.wildcard_users (aux_id INTEGER, aux_name TEXT)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO main.wildcard_users VALUES (1, 'Alice')")));
    QVERIFY(exec(QStringLiteral("INSERT INTO aux.wildcard_users VALUES (1, 'Bob')")));

    const Query query(fixtureDatabase());
    const auto main = TableRef::qualified({"main", "wildcard_users"});
    const auto aux = TableRef::qualified({"aux", "wildcard_users"});
    const auto checkConflict = [](const CompilationResult& result) {
        const auto* error = std::get_if<CompileError>(&result);
        QVERIFY(error);
        QVERIFY(error->message.contains(QStringLiteral("wildcard_users")));
        QVERIFY(error->message.contains(QStringLiteral("use unique table aliases")));
    };

    auto collision = query.selectAll(main).join(aux, main["main_id"] == aux["aux_id"]);
    checkConflict(collision.build());
    checkConflict(collision.build(Dialect::PostgreSQL));
    checkConflict(collision.build(Dialect::SqlServer));
    checkConflict(query.selectAll(main).crossJoin(aux.as("wildcard_users")).build());
    checkConflict(query.selectAll(main.as("wildcard_users")).crossJoin(aux).build());

    auto caseOnly = query.selectAll(main).crossJoin(aux.as("WILDCARD_USERS"));
    checkConflict(caseOnly.build(Dialect::SQLite));
    QVERIFY(std::holds_alternative<CompiledQuery>(caseOnly.build(Dialect::PostgreSQL)));
    QVERIFY(std::holds_alternative<CompiledQuery>(caseOnly.build(Dialect::SqlServer)));

    const auto u = main.as("u");
    const auto v = aux.as("v");
    const QVariantMap expected{{"main_id", 1}, {"main_name", QStringLiteral("Alice")}};
    const auto checkRows = [&](const QList<QVariantMap>& rows) {
        QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first(), expected);
    };
    checkRows(query.selectAll(u).join(v, u["main_id"] == v["aux_id"]).execute().rows);
    checkRows(query.selectAll(main).join(v, main["main_id"] == v["aux_id"]).execute().rows);
}

void sqlbuilder_unit_test::test_shorthand_crud()
{
    using namespace QSqlBuilder;
    using QSqlBuilderInternal::Rejected;
    SKIP_WITHOUT_SQLITE();
    QVERIFY(exec(QStringLiteral(
        "CREATE TABLE \"sales.eu \"\"archive\"\"\" "
        "(\"amount.total\" INTEGER, \"display name\" TEXT, \"quoted\"\"text\" TEXT, "
        "\"(SELECT 1)\" TEXT, \"x] --\" TEXT, \"*\" TEXT)")));
    const QString table = QStringLiteral("sales.eu \"archive\"");
    const QString quotedName = QStringLiteral("quoted\"text");
    const QStringList fields{"amount.total", "display name", quotedName, "(SELECT 1)", "x] --", "*"};
    const QVariantList values{7, QStringLiteral("Alice"), QStringLiteral("quote"), QStringLiteral("expression"),
                              QStringLiteral("bracket"), QStringLiteral("asterisk")};
    const Query query(fixtureDatabase());
    auto insert = query.insert(table, fields).values(values);
    compareStatement(insert.build(Dialect::PostgreSQL), QStringLiteral(
        "INSERT INTO \"sales.eu \"\"archive\"\"\" "
        "(\"amount.total\", \"display name\", \"quoted\"\"text\", \"(SELECT 1)\", \"x] --\", \"*\") "
        "VALUES (?, ?, ?, ?, ?, ?);"), values);
    compareStatement(insert.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [sales.eu \"archive\"] "
        "([amount.total], [display name], [quoted\"text], [(SELECT 1)], [x]] --], [*]) VALUES (?, ?, ?, ?, ?, ?);"),
        values);
    const auto inserted = std::move(insert).execute();
    QVERIFY2(inserted, qPrintable(inserted.error.text()));

    auto select = query.select(table, fields);
    compareStatement(select.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"sales.eu \"\"archive\"\"\".\"amount.total\", \"sales.eu \"\"archive\"\"\".\"display name\", "
        "\"sales.eu \"\"archive\"\"\".\"quoted\"\"text\", \"sales.eu \"\"archive\"\"\".\"(SELECT 1)\", "
        "\"sales.eu \"\"archive\"\"\".\"x] --\", \"sales.eu \"\"archive\"\"\".\"*\" "
        "FROM \"sales.eu \"\"archive\"\"\";"), {});
    const auto rows = std::move(select).execute().rows;
    QCOMPARE(rows.size(), 1);
    const auto row = rows.first();
    QCOMPARE(row.size(), fields.size());
    for (int i = 0; i < fields.size(); ++i)
        if (fields.at(i) != quotedName)
            QCOMPARE(row.value(fields.at(i)), values.at(i));

    const TableRef source(table);
    // QSQLITE can remove double quotes from the result name, so read it through an alias.
    const auto quoted = query.select(source, {source[quotedName].as("quoted")}).execute().rows;
    QCOMPARE(quoted.size(), 1);
    QCOMPARE(quoted.first().value("quoted"), values.at(2));
    auto update = query.update(table).set(quotedName, QStringLiteral("after")).set("display name", "Bob")
                      .where(source["amount.total"] == 7);
    compareStatement(update.build(Dialect::PostgreSQL), QStringLiteral(
        "UPDATE \"sales.eu \"\"archive\"\"\" SET \"quoted\"\"text\" = ?, \"display name\" = ? "
        "WHERE \"sales.eu \"\"archive\"\"\".\"amount.total\" = ?;"),
        {QStringLiteral("after"), QStringLiteral("Bob"), 7});
    const auto changed = std::move(update).execute();
    QVERIFY2(changed, qPrintable(changed.error.text()));
    QCOMPARE(changed.rowsAffected, 1);
    const auto updated = query.select(source, {source[quotedName].as("quoted"), source["display name"]}).execute().rows;
    QCOMPARE(updated.size(), 1);
    QCOMPARE(updated.first().value("quoted").toString(), QStringLiteral("after"));
    QCOMPARE(updated.first().value("display name").toString(), QStringLiteral("Bob"));

    auto remove = query.deleteFrom(table).where(source["amount.total"] == 7);
    compareStatement(remove.build(Dialect::SqlServer), QStringLiteral(
        "DELETE FROM [sales.eu \"archive\"] WHERE [sales.eu \"archive\"].[amount.total] = ?;"), {7});
    const auto removed = std::move(remove).execute();
    QVERIFY2(removed, qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    const auto left = query.selectAll(table).execute();
    QVERIFY(left);
    QVERIFY(left.rows.isEmpty());

    const Users u;
    static_assert(std::is_same_v<decltype(query.update("users").set("name", "Bob")), Updater>);
    // The dynamic form on a declared table compiles and binds, unchecked: a name takes any
    // QVariant and no column type applies, while sqlNull still asks for one
    static_assert(std::is_same_v<decltype(query.update(u).set("name", "Bob")), Updater>);
    static_assert(std::is_same_v<decltype(query.update(u).set("name", QVariant(7))), Updater>);
    static_assert(std::is_same_v<decltype(query.update(u).set("name", sqlNull)), Rejected>);
    static_assert(std::is_same_v<decltype(query.update(u).set(u.name, sqlNull)), Updater>);
    static_assert(std::is_same_v<decltype(query.update(u).set(u.roleId, "text")), Rejected>);
    static_assert(std::is_same_v<decltype(query.update("users").set("name", sqlNull)), Rejected>);
    static_assert(std::is_same_v<decltype(query.deleteFrom(u)), Deleter>);
    compareStatement(query.update("users").set("name", "Bob").allRows().build(Dialect::PostgreSQL),
                     QStringLiteral("UPDATE \"users\" SET \"name\" = ?;"), {QStringLiteral("Bob")});
    compareStatement(query.deleteFrom("users").allRows().build(Dialect::PostgreSQL),
                     QStringLiteral("DELETE FROM \"users\";"), {});
    // a named QString is the string overload too, a literal or not
    const Query named(fixtureDatabase());
    compareStatement(named.update(QStringLiteral("users")).set("name", "Bob").allRows().build(Dialect::PostgreSQL),
                     QStringLiteral("UPDATE \"users\" SET \"name\" = ?;"), {QStringLiteral("Bob")});
    QVERIFY(std::holds_alternative<CompileError>(named.update(QStringLiteral("users")).build()));
    QVERIFY(std::holds_alternative<CompileError>(query.select(table, {}).build()));
    QVERIFY(std::holds_alternative<CompileError>(query.select(source, {}).build()));
    QVERIFY(std::holds_alternative<CompileError>(query.select(table, {" "}).build()));
    QVERIFY(std::holds_alternative<CompileError>(query.select("", fields).build()));
    QVERIFY(std::holds_alternative<CompileError>(query.update(table).set(" ", 1).allRows().build()));
    QVERIFY(std::holds_alternative<CompileError>(query.update(table).set("name", 1).build()));
    QVERIFY(std::holds_alternative<CompileError>(query.deleteFrom(table).build()));
}

void sqlbuilder_unit_test::test_error_reporting()
{
    SKIP_WITHOUT_SQLITE();

    Query noQuery(fixtureDatabase());

    noQuery.selectAll(QStringLiteral("no_table")).execute().rows;
    QVERIFY(noQuery.lastError().isValid());

    noQuery.selectAll(QStringLiteral("no_table")).crossJoin(QSqlBuilder::TableRef("fuu")).execute().rows;
    QVERIFY(noQuery.lastError().isValid());

    noQuery.insert(QStringLiteral("no_table"), {QStringLiteral("lol")}).values({112, 3333}).execute();
    QVERIFY(noQuery.lastError().isValid());

    noQuery.deleteFrom(QStringLiteral("no_table")).where(OP::GE(QStringLiteral("dfdf"), 33333)).execute();
    QVERIFY(noQuery.lastError().isValid());

    noQuery.update(QStringLiteral("no_table")).set(QStringLiteral("asdf"), QStringLiteral("asfasf")).execute();
    QVERIFY(noQuery.lastError().isValid());

    Query query(fixtureDatabase());

    query.selectAll(TARGET_TABLE).where(OP::EQ(QStringLiteral("fuubar"), QStringLiteral("sOmEcRaZy_sTuFf"))).execute().rows;
    QVERIFY(query.lastError().isValid());

    query.select(TARGET_TABLE, {QStringLiteral("_id")}).limit(1).execute().rows;
    QVERIFY(!query.lastError().isValid());

    query.select(TARGET_TABLE, {QStringLiteral("_id")})
        .join(QSqlBuilder::TableRef(QStringLiteral("no_table")),
              QSqlBuilder::TableRef(TARGET_TABLE)["_otype"] == QSqlBuilder::ColumnRef(QStringLiteral("asdfaf")), Join::LEFT)
        .limit(1)
        .execute().rows;
    QVERIFY(query.lastError().isValid());

    query.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("sdfgsdg"), 3333)).execute();
    QVERIFY(query.lastError().isValid());

    const auto noRows = query.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), -11)).execute();
    QVERIFY(noRows);
    QCOMPARE(noRows.rowsAffected, 0);
    QVERIFY(!query.lastError().isValid());

    query.insert(TARGET_TABLE, {QStringLiteral("olol")}).values({QStringLiteral("FUUUU")}).execute();
    QVERIFY(query.lastError().isValid());

    // no where(): refused by the library before the driver is asked
    query.update(TARGET_TABLE).set(QStringLiteral("hdfdfh"), QStringLiteral("asfasf")).set(QStringLiteral("sdsdg"), 33).execute();
    QVERIFY2(query.lastError().isValid(), qPrintable(query.lastError().text()));
    QCOMPARE(query.lastError().type(), QSqlError::StatementError);

    // the same unknown SET column with a WHERE: refused by SQLite
    query.update(TARGET_TABLE).set(QStringLiteral("hdfdfh"), QStringLiteral("asfasf")).set(QStringLiteral("sdsdg"), 33)
        .where(OP::GT(QStringLiteral("_id"), 100))
        .execute();
    QVERIFY2(query.lastError().isValid(), qPrintable(query.lastError().text()));
}

/***************************************************************************************/

void sqlbuilder_unit_test::test_injected_connection_outlives_queries()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("injected_shared"), databaseFile()).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("injected_shared"), false);
        QVERIFY(db.isOpen());
        const int connections = QSqlDatabase::connectionNames().count();

        {
            // two Query objects over one caller-owned connection
            Query writer(db);
            const Query reader(db);


            const auto updated = writer.update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("SHARED"))
                                      .where(OP::EQ(QStringLiteral("_id"), 3))
                                      .execute();
            QVERIFY2(updated, qPrintable(updated.error.text()));

            // one connection: one Query sees what the other one wrote
            const auto rows = reader.select(TARGET_TABLE, {QStringLiteral("descr")})
                                  .where(OP::EQ(QStringLiteral("_id"), 3))
                                  .execute().rows;
            QVERIFY2(!reader.hasError(), qPrintable(reader.lastError().text()));
            QCOMPARE(rows.count(), 1);
            QCOMPARE(rows.first()[QStringLiteral("descr")].toString(), QStringLiteral("SHARED"));
        }

        // destroying both must not close, invalidate or remove the connection
        QVERIFY2(db.isOpen(), "a Query destructor closed the borrowed connection");
        QVERIFY(db.isValid());
        QVERIFY(QSqlDatabase::contains(QStringLiteral("injected_shared")));
        QCOMPARE(QSqlDatabase::connectionNames().count(), connections);

        QSqlQuery probe(db);
        QVERIFY2(probe.exec(QStringLiteral("SELECT _id FROM some_object")), qPrintable(probe.lastError().text()));
        int rows = 0;
        while (probe.next())
            ++rows;
        QVERIFY(rows >= 5);
    }

    QSqlDatabase::removeDatabase(QStringLiteral("injected_shared"));
}

void sqlbuilder_unit_test::test_separate_connections_do_not_mix()
{
    SKIP_WITHOUT_SQLITE();

    // two independent in-memory databases holding a table with the same name
    for (const QString& name : {QStringLiteral("left_db"), QStringLiteral("right_db")})
    {
        QVERIFY(!addConnection(name, QStringLiteral(":memory:")).isEmpty());

        QSqlQuery create(QSqlDatabase::database(name, false));
        QVERIFY2(create.exec(QStringLiteral("CREATE TABLE marker (id INTEGER PRIMARY KEY, tag TEXT NOT NULL)")),
                 qPrintable(create.lastError().text()));
    }

    {
        const QSqlDatabase left = QSqlDatabase::database(QStringLiteral("left_db"), false);
        const QSqlDatabase right = QSqlDatabase::database(QStringLiteral("right_db"), false);

        const Query leftQuery(left);
        const Query rightQuery(right);
        QCOMPARE(QStringLiteral("marker"), QStringLiteral("marker"));

        QVERIFY2(leftQuery.executeSql(QStringLiteral("INSERT INTO marker (tag) VALUES ('LEFT_ONLY')")).isActive(),
                 qPrintable(leftQuery.lastError().text()));
        QVERIFY2(rightQuery.executeSql(QStringLiteral("INSERT INTO marker (tag) VALUES ('RIGHT_ONLY')")).isActive(),
                 qPrintable(rightQuery.lastError().text()));

        const auto leftRows = leftQuery.selectAll(QStringLiteral("marker")).execute().rows;
        QVERIFY2(!leftQuery.hasError(), qPrintable(leftQuery.lastError().text()));
        QCOMPARE(leftRows.count(), 1);
        QCOMPARE(leftRows.first()[QStringLiteral("tag")].toString(), QStringLiteral("LEFT_ONLY"));

        const auto rightRows = rightQuery.selectAll(QStringLiteral("marker")).execute().rows;
        QVERIFY2(!rightQuery.hasError(), qPrintable(rightQuery.lastError().text()));
        QCOMPARE(rightRows.count(), 1);
        QCOMPARE(rightRows.first()[QStringLiteral("tag")].toString(), QStringLiteral("RIGHT_ONLY"));

        // ...and neither of them is the fixture file database
        const Query fileQuery(fixtureDatabase());
        QCOMPARE(fileQuery.select(TARGET_TABLE, {QStringLiteral("_id")})
                     .where(OP::EQ(QStringLiteral("_id"), 1))
                     .execute().rows
                     .count(),
                 1);
    }

    QSqlDatabase::removeDatabase(QStringLiteral("left_db"));
    QSqlDatabase::removeDatabase(QStringLiteral("right_db"));
}

void sqlbuilder_unit_test::test_query_move()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("moved_db"), databaseFile()).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("moved_db"), false);

        Query original(db);
        auto prepared = original.select(TARGET_TABLE, {QStringLiteral("name")}).where(OP::EQ(QStringLiteral("_id"), 2));

        Query moved(std::move(original));

        // a builder prepared before the move keeps working on the moved-to Query...
        const auto rows = std::move(prepared).execute().rows;
        QVERIFY2(!moved.hasError(), qPrintable(moved.lastError().text()));
        QCOMPARE(rows.count(), 1);
        QCOMPARE(rows.first()[QStringLiteral("name")].toString(), QStringLiteral("NAME_2"));

        // ...while the moved-from Query reports the misuse instead of dereferencing a null state
        QVERIFY_EXCEPTION_THROWN(original.executeSql(QStringLiteral("SELECT 1")), std::logic_error);
        QVERIFY_EXCEPTION_THROWN(original.selectAll(TARGET_TABLE), std::logic_error);
        QVERIFY_EXCEPTION_THROWN(original.lastError(), std::logic_error);

        Query reassigned(db);
        reassigned = std::move(moved);
        QVERIFY(reassigned.executeSql(QStringLiteral("SELECT 1")).isActive());
        QVERIFY_EXCEPTION_THROWN(moved.executeSql(QStringLiteral("SELECT 1")), std::logic_error);

        // self-move-assignment leaves the query usable
        Query& alias = reassigned;
        reassigned = std::move(alias);
        QVERIFY(reassigned.executeSql(QStringLiteral("SELECT 1")).isActive());
        QCOMPARE(reassigned.select(SECOND_TABLE, {QStringLiteral("_id")}).limit(1).execute().rows.count(), 1);
    }

    // the moved-from objects above are destroyed here: nothing must crash
    QSqlDatabase::removeDatabase(QStringLiteral("moved_db"));
}

void sqlbuilder_unit_test::test_generators_outlive_temporary_query()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("builder_db"), databaseFile()).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("builder_db"), false);

        // every generator is stored past the statement that created it from a
        // temporary Query, so the Query is already gone when it is performed
        auto selector = Query(db)
                            .select(TARGET_TABLE, {QStringLiteral("name")})
                            .where(OP::EQ(QStringLiteral("_id"), 1));
        auto deleter = Query(db).deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), -1));
        auto updater = Query(db).update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("RETAINED"))
                           .where(OP::EQ(QStringLiteral("_id"), 5));
        auto inserter = Query(db)
                            .insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")});

        const auto selected = std::move(selector).execute().rows;
        QCOMPARE(selected.count(), 1);
        QCOMPARE(selected.first()[QStringLiteral("name")].toString(), QStringLiteral("NAME_1"));

        // no row matched: executed fine, zero rows affected
        const auto deleted = std::move(deleter).execute();
        QVERIFY(deleted.succeeded());
        QCOMPARE(deleted.rowsAffected, 0);
        const auto updated = std::move(updater).execute();
        QVERIFY(updated.succeeded());
        QCOMPARE(updated.rowsAffected, 1);

        if (m_returningSupported)
        {
            const auto inserted = std::move(inserter)
                                      .values({42, QStringLiteral("GUID_RETAINED"), QStringLiteral("RETAINED")})
                                      .returning({"_id"})
                                      .execute();
            QVERIFY(inserted.succeeded());
            QCOMPARE(inserted.rows.count(), 1);
        }
    }

    QSqlDatabase::removeDatabase(QStringLiteral("builder_db"));

}

void sqlbuilder_unit_test::test_unusable_connection_rejected()
{
    static_assert(!std::is_default_constructible_v<Query>);
    static_assert(!std::is_constructible_v<Query, QString>);
    static_assert(!std::is_constructible_v<Query, QString, QString>);

    // a handle without a driver: default-constructed or never added
    QVERIFY_EXCEPTION_THROWN(Query{QSqlDatabase()}, std::invalid_argument);
    QVERIFY_EXCEPTION_THROWN(Query(QSqlDatabase::database(QStringLiteral("never_added"), false)),
                             std::invalid_argument);

    SKIP_WITHOUT_SQLITE();

    // a valid connection that is not open
    const QString name = QStringLiteral("not_opened");
    {
        const QSqlDatabase closed = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        QVERIFY_EXCEPTION_THROWN(Query{closed}, std::invalid_argument);

        // the caller keeps the full ownership: nothing is opened or removed
        QVERIFY(!closed.isOpen());
        QVERIFY(QSqlDatabase::contains(name));
    }
    QSqlDatabase::removeDatabase(name);
}

void sqlbuilder_unit_test::test_connection_closed_under_query()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("closed_db"), databaseFile()).isEmpty());

    {
        QSqlDatabase db = QSqlDatabase::database(QStringLiteral("closed_db"), false);
        Query query(db);

        // the owner is free to close its connection: the Query must fail
        // predictably. QSqlQuery::exec() alone would only warn here and set no lastError()
        db.close();

        const QSqlQuery raw = query.executeSql(QStringLiteral("SELECT 1"));
        QVERIFY(!raw.isActive());
        // detached from the closed connection as well, not merely inactive
        QVERIFY(raw.driver() != db.driver());
        QVERIFY(query.hasError());
        QVERIFY(query.lastError().type() == QSqlError::ConnectionError);

        using Status = QSqlBuilder::ExecutionResult::Status;

        // Nothing is compiled from the connection, and still a statement that cannot reach
        // it is a connection error, not a failed compilation
        const auto unselected = query.selectAll(TARGET_TABLE).execute();
        QCOMPARE(unselected.status, Status::ConnectionError);
        QVERIFY(unselected.rows.isEmpty());
        QCOMPARE(unselected.error.type(), QSqlError::ConnectionError);
        QVERIFY(query.hasError());

        const auto uninserted = query.insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                                    .values({1, QStringLiteral("GUID_CLOSED"), QStringLiteral("CLOSED")})
                                    .execute();
        QCOMPARE(uninserted.status, Status::ConnectionError);
        QVERIFY(uninserted.rows.isEmpty());
        QCOMPARE(uninserted.rowsAffected, -1);
        QVERIFY(query.hasError());

        const auto undeleted = query.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), 1)).execute();
        QCOMPARE(undeleted.status, Status::ConnectionError);
        QCOMPARE(undeleted.rowsAffected, -1);
        QVERIFY(query.hasError());

        const auto unupdated = query.update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("CLOSED"))
                                   .where(OP::EQ(QStringLiteral("_id"), 1))
                                   .execute();
        QCOMPARE(unupdated.status, Status::ConnectionError);
        QCOMPARE(unupdated.rowsAffected, -1);
        QVERIFY(query.hasError());

        const auto unbegun = query.transact([]{});
        QCOMPARE(unbegun.status, QSqlBuilder::TransactionStatus::BeginFailed);
        QVERIFY(!unbegun);

        // nothing was executed behind the closed connection; no automatic
        // reconnect either, the owner reopens and the Query keeps working.
        // The recorded error is only replaced by the next statement, as usual.
        QVERIFY(db.open());
        QVERIFY(query.executeSql(QStringLiteral("SELECT 1")).isActive());
        QVERIFY(!query.hasError());
        QCOMPARE(query.select(TARGET_TABLE, {QStringLiteral("_id")})
                     .where(OP::EQ(QStringLiteral("name"), QStringLiteral("CLOSED")))
                     .execute().rows
                     .count(),
                 0);
    }

    QSqlDatabase::removeDatabase(QStringLiteral("closed_db"));
}

void sqlbuilder_unit_test::test_removed_connection_never_falls_back()
{
    SKIP_WITHOUT_SQLITE();

    // an unrelated default connection, as an application may have one: a
    // QSqlQuery built from an invalidated handle would silently run on it
    QVERIFY(!addConnection(QString::fromLatin1(QSqlDatabase::defaultConnection), QStringLiteral(":memory:")).isEmpty());
    QVERIFY(!addConnection(QStringLiteral("removed_db"), databaseFile()).isEmpty());

    {
        QSqlQuery witness(QSqlDatabase::database());
        QVERIFY(witness.exec(QStringLiteral("CREATE TABLE witness (id INTEGER PRIMARY KEY)")));

        Query query(QSqlDatabase::database(QStringLiteral("removed_db"), false));

        // the owner breaks Qt's rule and removes the connection while a Query
        // still uses it: Qt answers with its "still in use" warning below and
        // invalidates every handle to the connection
        QSqlDatabase::removeDatabase(QStringLiteral("removed_db"));

        // the original statement is not executed anywhere...
        QSqlQuery failed = query.executeSql(QStringLiteral("INSERT INTO witness VALUES (1)"));
        QVERIFY(!failed.isActive());
        QVERIFY(query.hasError());
        QVERIFY(query.lastError().type() == QSqlError::ConnectionError);

        // ...and the returned object is kept around to prove it is detached
        // rather than attached to some other connection: Qt's default
        // construction would attach it to the default one, and a later
        // statement through it would run there
        QVERIFY(failed.driver() != QSqlDatabase::database().driver());
        QVERIFY(!failed.exec(QStringLiteral("INSERT INTO witness VALUES (2)"))); // Qt warns "database not open"
        QVERIFY(!failed.prepare(QStringLiteral("INSERT INTO witness VALUES (3)")));
        QVERIFY(!failed.exec());

        const auto unbegun = query.transact([]{});
        QCOMPARE(unbegun.status, QSqlBuilder::TransactionStatus::BeginFailed);
        QVERIFY(query.hasError());

        // nothing leaked onto the default connection
        QVERIFY(witness.exec(QStringLiteral("SELECT COUNT(*) FROM witness")));
        QVERIFY(witness.next());
        QCOMPARE(witness.value(0).toInt(), 0);
    }

    QSqlDatabase::removeDatabase(QStringLiteral("removed_db"));
    QSqlDatabase::removeDatabase(QString::fromLatin1(QSqlDatabase::defaultConnection));
}

void sqlbuilder_unit_test::test_connection_thread_affinity()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("main_thread_db"), databaseFile()).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("main_thread_db"), false);

        // the handle belongs to this thread: using it from another one is
        // rejected instead of touching the driver there
        std::exception_ptr rejection;
        std::thread other([&]{
            try
            {
                Query foreign(db);
            }
            catch (...)
            {
                rejection = std::current_exception();
            }
        });
        other.join();

        QVERIFY(rejection != nullptr);
        bool runtimeError = false;
        try
        {
            std::rethrow_exception(rejection);
        }
        catch (const std::runtime_error&)
        {
            runtimeError = true;
        }
        QVERIFY(runtimeError);

        // ...and in its own thread the same handle is accepted as usual
        const Query own(db);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("main_thread_db"));

    // the supported pattern, one connection per thread, works concurrently now
    // that the library keeps no connection of its own
    const QStringList markers {QStringLiteral("FIRST_WORKER"), QStringLiteral("SECOND_WORKER")};
    const auto runWorker = [&markers](const int index) -> bool
    {
        const QString name = QStringLiteral("worker_db_%1").arg(index);

        bool ok = false;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            db.setDatabaseName(QStringLiteral(":memory:"));
            ok = db.open();

            QSqlQuery setup(db);
            ok = ok && setup.exec(QStringLiteral("CREATE TABLE marker (tag TEXT NOT NULL)"));
            ok = ok && setup.exec(QStringLiteral("INSERT INTO marker (tag) VALUES ('%1')").arg(markers[index]));

            const Query query(db);
            const auto rows = query.selectAll(QStringLiteral("marker")).execute().rows;
            ok = ok && !query.hasError() && rows.count() == 1
                 && rows.first()[QStringLiteral("tag")].toString() == markers[index];

            db.close();
        }
        QSqlDatabase::removeDatabase(name);
        return ok;
    };

    bool results[] = {false, false};
    std::thread first([&]{ results[0] = runWorker(0); });
    std::thread second([&]{ results[1] = runWorker(1); });
    first.join();
    second.join();

    QVERIFY2(results[0], "first worker thread failed");
    QVERIFY2(results[1], "second worker thread failed");
    QVERIFY(!QSqlDatabase::contains(QStringLiteral("worker_db_0")));
    QVERIFY(!QSqlDatabase::contains(QStringLiteral("worker_db_1")));
}

void sqlbuilder_unit_test::test_foreign_thread_execution_rejected()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("foreign_db"), databaseFile()).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("foreign_db"), false);
        Query borrowed(db);

        // the thread is checked at execution time as well: a Query that ended
        // up in another thread reports a connection error for every operation,
        // before touching the driver
        int refused = 0;
        std::thread other([&]{
            const auto countRefusal = [&refused](const Query& query)
            {
                refused += query.hasError() && query.lastError().type() == QSqlError::ConnectionError;
            };

            borrowed.executeSql(QStringLiteral("SELECT 1"));
            countRefusal(borrowed);

            borrowed.select(TARGET_TABLE, {QStringLiteral("_id")}).limit(1).execute().rows;
            countRefusal(borrowed);

            borrowed.insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                .values({1, QStringLiteral("FOREIGN"), QStringLiteral("FOREIGN")})
                .execute();
            countRefusal(borrowed);

            borrowed.update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("FOREIGN"))
                .where(OP::EQ(QStringLiteral("_id"), 1))
                .execute();
            countRefusal(borrowed);

            borrowed.deleteFrom(TARGET_TABLE).where(OP::EQ(QStringLiteral("_id"), 1)).execute();
            countRefusal(borrowed);

            borrowed.transact([]{});
            countRefusal(borrowed);
        });
        other.join();

        QCOMPARE(refused, 6);

        // nothing was executed in the foreign thread...
        const auto rows = borrowed.select(TARGET_TABLE, {QStringLiteral("descr")})
                              .where(OP::EQ(QStringLiteral("_id"), 1))
                              .execute().rows;
        QVERIFY2(!borrowed.hasError(), qPrintable(borrowed.lastError().text()));
        QCOMPARE(rows.count(), 1);
        QVERIFY(rows.first()[QStringLiteral("descr")].toString().isEmpty());

        // ...and the connection still works in its own thread
        QVERIFY(borrowed.executeSql(QStringLiteral("SELECT 1")).isActive());
    }

    QSqlDatabase::removeDatabase(QStringLiteral("foreign_db"));
}

void sqlbuilder_unit_test::test_connection_without_owning_thread_rejected()
{
    SKIP_WITHOUT_SQLITE();

    // a connection whose owning thread has finished: the driver object is
    // still alive, but it has no thread left and must not be used from any
    const QString name = QStringLiteral("orphan_db");
    QSqlDatabase orphan;
    bool opened = false;
    {
        std::thread creator([&]{
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            db.setDatabaseName(QStringLiteral(":memory:"));
            opened = db.open();
            orphan = db;
        });
        creator.join();
    }
    QVERIFY(opened);
    QVERIFY(orphan.isValid());

    // refused before the driver is asked anything, as "no owning thread" is
    // not the same as "any thread"
    QVERIFY_EXCEPTION_THROWN(Query{orphan}, std::runtime_error);

    // the owner thread is gone; the test disposes of the connection itself
    orphan = QSqlDatabase();
    QSqlDatabase::removeDatabase(name);
    QVERIFY(!QSqlDatabase::contains(name));
}

void sqlbuilder_unit_test::test_transaction_survives_query_reassignment()
{
    SKIP_WITHOUT_SQLITE();

    // two independent connections to the same file: the second one must not
    // see the first one's uncommitted rows
    QVERIFY(!addConnection(QStringLiteral("trx_db_a"), databaseFile()).isEmpty());
    QVERIFY(!addConnection(QStringLiteral("trx_db_b"), databaseFile()).isEmpty());

    const auto committedRows = [](const QString& connection, const QString& name)
    {
        const Query counter(QSqlDatabase::database(connection, false));
        return counter.select(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::EQ(QStringLiteral("name"), name)).execute().rows.count();
    };

    {
        const QSqlDatabase dbA = QSqlDatabase::database(QStringLiteral("trx_db_a"), false);
        const QSqlDatabase dbB = QSqlDatabase::database(QStringLiteral("trx_db_b"), false);

        // commit: inside the callback the Query is re-pointed at another
        // connection, so nothing but the transaction itself holds the first
        // context any more
        Query query(dbA);
        const auto commit = query.transact([&]{
            query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(62, 'GUID_REASSIGNED', 'TRX_REASSIGNED_COMMIT')"));
            QVERIFY(!query.hasError());

            query = Query(dbB);
        });
        QCOMPARE(commit.status, QSqlBuilder::TransactionStatus::Committed);
        QVERIFY(query.executeSql(QStringLiteral("SELECT 1")).isActive());
        QCOMPARE(committedRows(QStringLiteral("trx_db_a"), QStringLiteral("TRX_REASSIGNED_COMMIT")), 1);
        QCOMPARE(committedRows(QStringLiteral("trx_db_b"), QStringLiteral("TRX_REASSIGNED_COMMIT")), 1);

        // rollback: a failure recorded on the first connection must still count
        // after the Query has moved on to the second one
        query = Query(dbA);
        const auto rollback = query.transact([&]{
            query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(63, 'GUID_REASSIGNED', 'TRX_REASSIGNED_ROLLBACK')"));
            QVERIFY(!query.hasError());

            // NOT NULL violation on the same connection
            query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(64, NULL, 'TRX_REASSIGNED_ROLLBACK')"));
            QVERIFY(query.hasError());

            query = Query(dbB);
        });
        QCOMPARE(rollback.status, QSqlBuilder::TransactionStatus::RolledBack);
        QCOMPARE(committedRows(QStringLiteral("trx_db_a"), QStringLiteral("TRX_REASSIGNED_ROLLBACK")), 0);

        // moved-from: the Query is emptied inside the callback and the context
        // is released right there; nothing may throw and the transaction must
        // still be finalized on the original connection
        query = Query(dbA);
        const auto finalized = query.transact([&]{
            query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(65, 'GUID_REASSIGNED', 'TRX_REASSIGNED_MOVED')"));
            QVERIFY(!query.hasError());

            Query sink(std::move(query));
            Q_UNUSED(sink)
        });
        QCOMPARE(finalized.status, QSqlBuilder::TransactionStatus::Committed);
        QVERIFY_EXCEPTION_THROWN(query.executeSql(QStringLiteral("SELECT 1")), std::logic_error);
        QCOMPARE(committedRows(QStringLiteral("trx_db_a"), QStringLiteral("TRX_REASSIGNED_MOVED")), 1);
    }

    QSqlDatabase::removeDatabase(QStringLiteral("trx_db_a"));
    QSqlDatabase::removeDatabase(QStringLiteral("trx_db_b"));
}

/***************************************************************************************/

void sqlbuilder_unit_test::test_transaction_tracks_first_failure()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    // A failure used to be hidden by the last error only: the next successful
    // statement overwrote it and the failed statement's work was committed
    QSqlError original;
    const auto result = query.transact([&]{
        query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(57, NULL, 'TRX_HIDDEN_FAILURE')"));
        QVERIFY(query.hasError());
        original = query.lastError();

        // Nothing more reaches the driver on the connection: neither raw SQL...
        QVERIFY(!query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                 "(58, 'GUID_TR5', 'TRX_HIDDEN_FAILURE_OK')")).isActive());
        QVERIFY(query.hasError());
        QCOMPARE(query.lastError().type(), QSqlError::TransactionError);
        QVERIFY(query.lastError().databaseText().contains(original.databaseText()));
        QCOMPARE(query.lastError().nativeErrorCode(), original.nativeErrorCode());

        // ...nor a prepared statement, which says so through its status
        const auto refused = query.update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("REFUSED"))
                                  .where(OP::EQ(QStringLiteral("_id"), 1))
                                  .execute();
        QCOMPARE(refused.status, QSqlBuilder::ExecutionResult::Status::TransactionFailed);
        QCOMPARE(refused.rowsAffected, -1);
        QVERIFY(refused.error.databaseText().contains(original.databaseText()));
    });
    QCOMPARE(result.status, QSqlBuilder::TransactionStatus::RolledBack);
    QVERIFY(!result.committed());
    QVERIFY(!result);
    QVERIFY(result.error.isValid());
    QCOMPARE(result.error.text(), original.text());
    QCOMPARE(result.error.nativeErrorCode(), original.nativeErrorCode());
    QVERIFY(!result.rollbackError.isValid());
    QCOMPARE(query.lastError().text(), original.text());

    const auto rows = query.select(TARGET_TABLE, {QStringLiteral("name")})
                          .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_HIDDEN_FAILURE_OK")))
                          .execute().rows;
    QVERIFY(!query.hasError());
    QVERIFY(rows.isEmpty());
}

void sqlbuilder_unit_test::test_transaction_stops_after_failure()
{
    SKIP_WITHOUT_SQLITE();

    // SQLite ends the transaction itself for some errors; a statement sent after
    // such a failure would run in autocommit mode and survive the rollback
    QVERIFY(!addConnection(QStringLiteral("trx_autocommit"), QStringLiteral(":memory:")).isEmpty());
    QVERIFY(!addConnection(QStringLiteral("trx_bystander"), QStringLiteral(":memory:")).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("trx_autocommit"), false);
        QSqlQuery setup(db);
        QVERIFY2(setup.exec(QStringLiteral(
                     "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER UNIQUE ON CONFLICT ROLLBACK)")),
                  qPrintable(setup.lastError().text()));
        QVERIFY(setup.exec(QStringLiteral("INSERT INTO t VALUES (1, 10), (2, 20)")));

        Query a(db);
        Query b(db);
        Query bystander(QSqlDatabase::database(QStringLiteral("trx_bystander"), false));
        QVERIFY(bystander.executeSql(QStringLiteral("CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)")).isActive());

        const auto set = [](Query& query, int value) {
            return query.update(QStringLiteral("t")).set(QStringLiteral("v"), value)
                       .where(OP::EQ(QStringLiteral("id"), 1))
                       .execute();
        };

        QSqlError conflict;
        const auto result = a.transact([&]{
            QCOMPARE(set(a, 11).status, QSqlBuilder::ExecutionResult::Status::Success);

            // UNIQUE conflict with row 2: the ROLLBACK conflict clause ends the whole transaction
            const auto failed = set(b, 20);
            QCOMPARE(failed.status, QSqlBuilder::ExecutionResult::Status::ExecError);
            QVERIFY(failed.error.databaseText().contains(QStringLiteral("UNIQUE")));
            conflict = failed.error;

            // Nothing more is sent through either Query, and the refusal names the cause
            const auto refused = set(a, 12);
            QCOMPARE(refused.status, QSqlBuilder::ExecutionResult::Status::TransactionFailed);
            QCOMPARE(refused.rowsAffected, -1);
            QVERIFY(refused.error.databaseText().contains(conflict.databaseText()));
            const auto unselected = a.select(QStringLiteral("t"), {QStringLiteral("v")}).execute();
            QCOMPARE(unselected.status, QSqlBuilder::SelectResult::Status::TransactionFailed);
            QVERIFY(unselected.rows.isEmpty());
            QCOMPARE(a.lastError().type(), QSqlError::TransactionError);
            QVERIFY(!b.executeSql(QStringLiteral("UPDATE t SET v = 13 WHERE id = 1")).isActive());

            // Another connection is not affected
            QVERIFY(bystander.executeSql(QStringLiteral("INSERT INTO t VALUES (1, 10)")).isActive());
            QVERIFY(!bystander.hasError());
        });

        // SQLite has no transaction left to roll back, so the final ROLLBACK fails;
        // the first write went with the transaction and the third never ran
        QCOMPARE(result.status, QSqlBuilder::TransactionStatus::RollbackFailed);
        QCOMPARE(result.error.databaseText(), conflict.databaseText());
        QVERIFY(result.rollbackError.isValid());

        QSqlQuery check(db);
        QVERIFY(check.exec(QStringLiteral("SELECT v FROM t WHERE id = 1")));
        QVERIFY(check.next());
        QCOMPARE(check.value(0).toInt(), 10);
    }

    QSqlDatabase::removeDatabase(QStringLiteral("trx_autocommit"));
    QSqlDatabase::removeDatabase(QStringLiteral("trx_bystander"));
}

void sqlbuilder_unit_test::test_transaction_failed_call_without_error()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    // QSQLITE fails exec() of an empty statement without recording an error:
    // the returned flag alone has to fail the transaction
    const auto result = query.transact([&]{
        QVERIFY(query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                "(79, 'GUID_EMPTY', 'TRX_EMPTY')")).isActive());

        QVERIFY(!query.executeSql(QString()).isActive());
        QVERIFY(query.hasError());
    });
    QCOMPARE(result.status, QSqlBuilder::TransactionStatus::RolledBack);
    QCOMPARE(result.error.type(), QSqlError::StatementError);
    QVERIFY(!result.error.databaseText().isEmpty());
    QVERIFY(!result.rollbackError.isValid());
    QCOMPARE(query.lastError().text(), result.error.text());

    QVERIFY(query.select(TARGET_TABLE, {QStringLiteral("name")})
                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_EMPTY")))
                .execute().rows.isEmpty());
    QVERIFY(!query.hasError());
}

void sqlbuilder_unit_test::test_transaction_participation()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("trx_shared"), databaseFile()).isEmpty());

    {
        const QSqlDatabase db = QSqlDatabase::database(QStringLiteral("trx_shared"), false);
        Query a(db);
        Query b(db);

        // One connection, separate Query objects: a write through A, a failure
        // through B, then more work through A and through a builder retained
        // from a temporary Query. The failure through B decides the outcome,
        // and nothing sent after it reaches the driver any more.
        QSqlError original;
        const auto result = a.transact([&]{
            QVERIFY(a.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                               "(67, 'GUID_PART', 'TRX_PARTICIPATION')")).isActive());

            const auto null = typedNullString();
            const auto failed = b.update(TARGET_TABLE).set(QStringLiteral("guid"), null)
                                    .where(OP::EQ(QStringLiteral("_id"), 1))
                                    .execute();
            QVERIFY(!failed);
            QCOMPARE(failed.status, QSqlBuilder::ExecutionResult::Status::ExecError);
            QVERIFY(b.hasError());
            original = b.lastError();

            auto retained = Query(db).update(TARGET_TABLE).set(QStringLiteral("descr"), QStringLiteral("TRX_PARTICIPATION"))
                                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("NAME_1")));
            const auto refused = std::move(retained).execute();
            QCOMPARE(refused.status, QSqlBuilder::ExecutionResult::Status::TransactionFailed);
            QVERIFY(refused.error.databaseText().contains(original.databaseText()));

            QVERIFY(!a.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                 "(69, 'GUID_PART', 'TRX_PARTICIPATION')")).isActive());
            QVERIFY(a.hasError());
            QCOMPARE(a.lastError().type(), QSqlError::TransactionError);
        });

        QCOMPARE(result.status, QSqlBuilder::TransactionStatus::RolledBack);
        QCOMPARE(result.error.text(), original.text());
        QCOMPARE(result.error.nativeErrorCode(), original.nativeErrorCode());
        QVERIFY(!result.rollbackError.isValid());
        // the transaction's failure is what both Query objects report afterwards
        QCOMPARE(b.lastError().text(), original.text());
        QCOMPARE(a.lastError().text(), original.text());

        const auto written = a.select(TARGET_TABLE, {QStringLiteral("_id")})
                                 .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_PARTICIPATION")))
                                 .execute().rows;
        QVERIFY2(!a.hasError(), qPrintable(a.lastError().text()));
        QVERIFY(written.isEmpty());

        const auto touched = a.select(TARGET_TABLE, {QStringLiteral("descr")})
                                  .where(OP::EQ(QStringLiteral("name"), QStringLiteral("NAME_1")))
                                  .execute().rows;
        QVERIFY(!a.hasError());
        QCOMPARE(touched.count(), 1);
        QVERIFY(touched.first().value(QStringLiteral("descr")).isNull());
    }

    QSqlDatabase::removeDatabase(QStringLiteral("trx_shared"));
}

void sqlbuilder_unit_test::test_transaction_ignores_unrelated_failures()
{
    SKIP_WITHOUT_SQLITE();

    // an error recorded before the transaction is not part of it
    Query query(fixtureDatabase());
    query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES (70, NULL, 'TRX_STALE')"));
    QVERIFY(query.hasError());

    QVERIFY(!addConnection(QStringLiteral("trx_elsewhere"), QStringLiteral(":memory:")).isEmpty());

    {
        const QSqlDatabase other = QSqlDatabase::database(QStringLiteral("trx_elsewhere"), false);
        QSqlQuery setup(other);
        QVERIFY(setup.exec(QStringLiteral("CREATE TABLE some_object (_id INTEGER PRIMARY KEY, _otype INTEGER NOT NULL, "
                                          "guid TEXT NOT NULL, name TEXT NOT NULL)")));
        QVERIFY(setup.exec(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES (1, 'OTHER', 'ELSEWHERE')")));
        Query elsewhere(other);

        // ...and neither is a failure on another connection during the
        // transaction, where a transaction of its own is independent
        const auto result = query.transact([&]{
            QVERIFY(query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                   "(71, 'GUID_STALE', 'TRX_STALE_COMMIT')")).isActive());

            elsewhere.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES (2, NULL, 'IGNORED')"));
            QVERIFY(elsewhere.hasError());

            const auto inner = elsewhere.transact([&]{
                QVERIFY(elsewhere.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                            "(3, 'OTHER', 'TRX_ELSEWHERE')")).isActive());
            });
            QCOMPARE(inner.status, QSqlBuilder::TransactionStatus::Committed);
        });
        QCOMPARE(result.status, QSqlBuilder::TransactionStatus::Committed);
        QVERIFY(!result.error.isValid());
        QVERIFY(result);

        QCOMPARE(query.select(TARGET_TABLE, {QStringLiteral("name")})
                     .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_STALE_COMMIT")))
                     .execute().rows.count(), 1);
        QVERIFY(!query.hasError());
        QCOMPARE(elsewhere.select(TARGET_TABLE, {QStringLiteral("name")})
                     .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_ELSEWHERE")))
                     .execute().rows.count(), 1);
        QVERIFY(!elsewhere.hasError());
    }

    QSqlDatabase::removeDatabase(QStringLiteral("trx_elsewhere"));
}

void sqlbuilder_unit_test::test_transaction_exception_rolls_back()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());

    // Rolled back before the exception leaves transact(): on the same
    // connection an open transaction would still show its own rows
    bool caught = false;
    bool rolledBack = false;
    try
    {
        query.transact([&]{
            query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(74, 'GUID_THROW', 'TRX_EXCEPTION')"));
            QVERIFY(!query.hasError());
            throw std::runtime_error("boom");
        });
    }
    catch (const std::runtime_error&)
    {
        caught = true;
        // Only a SELECT that ran says so: a failed one proves no rollback
        const auto after = query.select(TARGET_TABLE, {QStringLiteral("name")})
                               .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_EXCEPTION")))
                               .execute();
        rolledBack = after.succeeded() && after.rows.isEmpty();
    }
    QVERIFY(caught);
    QVERIFY2(rolledBack, "the exception left the transaction open");

    // the connection is free for the next transaction
    const auto next = query.transact([&]{
        query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(75, 'GUID_THROW', 'TRX_AFTER_EXCEPTION')"));
    });
    QCOMPARE(next.status, QSqlBuilder::TransactionStatus::Committed);
    QCOMPARE(query.select(TARGET_TABLE, {QStringLiteral("name")})
                 .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_AFTER_EXCEPTION")))
                 .execute().rows.count(), 1);
}

void sqlbuilder_unit_test::test_transaction_finish_failures()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(!addConnection(QStringLiteral("trx_broken"), databaseFile()).isEmpty());

    {
        QSqlDatabase db = QSqlDatabase::database(QStringLiteral("trx_broken"), false);
        Query query(db);

        // The connection is closed inside the transaction: neither COMMIT nor
        // the ROLLBACK after it can be done, and nothing is reported committed
        const auto commit = query.transact([&]{
            QVERIFY(query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                   "(76, 'GUID_CLOSED', 'TRX_COMMIT_FAILED')")).isActive());
            db.close();
        });
        QCOMPARE(commit.status, QSqlBuilder::TransactionStatus::CommitFailed);
        QCOMPARE(commit.error.type(), QSqlError::ConnectionError);
        QCOMPARE(query.lastError().text(), commit.error.text());
        QCOMPARE(commit.rollbackError.type(), QSqlError::ConnectionError);

        QVERIFY(db.open());
        const auto committed = query.select(TARGET_TABLE, {QStringLiteral("name")})
                                   .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_COMMIT_FAILED")))
                                   .execute();
        QVERIFY2(committed, qPrintable(committed.error.text()));
        QVERIFY(committed.rows.isEmpty());

        // ...and when an operation fails after the connection is gone, that
        // operation's error is kept and the failed ROLLBACK is reported with it
        const auto rollback = query.transact([&]{
            QVERIFY(query.executeSql(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                                   "(77, 'GUID_CLOSED', 'TRX_ROLLBACK_FAILED')")).isActive());
            db.close();
            query.executeSql(QStringLiteral("SELECT 1"));
            QVERIFY(query.hasError());
        });
        QCOMPARE(rollback.status, QSqlBuilder::TransactionStatus::RollbackFailed);
        QCOMPARE(rollback.error.type(), QSqlError::ConnectionError);
        QCOMPARE(rollback.rollbackError.type(), QSqlError::ConnectionError);
        QCOMPARE(query.lastError().text(), rollback.error.text());

        // An exception on top: the callback's exception is what propagates,
        // the failed ROLLBACK is neither lost nor thrown in its place
        QVERIFY(db.open());
        QTest::ignoreMessage(QtWarningMsg, "ROLLBACK failed after an exception: "
            "database connection is not open QSqlBuilder::Query");
        QVERIFY_EXCEPTION_THROWN(query.transact([&]{
            db.close();
            throw std::runtime_error("boom");
        }), std::runtime_error);
        QCOMPARE(query.lastError().type(), QSqlError::ConnectionError);

        QVERIFY(db.open());
        const auto rolledBack = query.select(TARGET_TABLE, {QStringLiteral("name")})
                                    .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_ROLLBACK_FAILED")))
                                    .execute();
        QVERIFY2(rolledBack, qPrintable(rolledBack.error.text()));
        QVERIFY(rolledBack.rows.isEmpty());
    }

    QSqlDatabase::removeDatabase(QStringLiteral("trx_broken"));
}

void sqlbuilder_unit_test::test_unconditional_update_requires_opt_in()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE bulk_sample (id INTEGER PRIMARY KEY, label TEXT, note TEXT)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO bulk_sample (label) VALUES ('A'), ('B'), ('C')")));

    Query query(fixtureDatabase());
    const auto marked = [&] {
        return query.select(QStringLiteral("bulk_sample"), {QStringLiteral("id")})
                   .where(OP::EQ(QStringLiteral("note"), QStringLiteral("BULK")))
                   .execute().rows.count();
    };

    // refused before it reaches the driver
    auto unconditional = query.update(QStringLiteral("bulk_sample")).set(QStringLiteral("note"), QStringLiteral("BULK"));
    QVERIFY(std::holds_alternative<QSqlBuilder::CompileError>(unconditional.build()));
    const auto refused = std::move(unconditional).execute();
    QCOMPARE(refused.status, QSqlBuilder::ExecutionResult::Status::CompileError);
    QCOMPARE(refused.rowsAffected, -1);
    QCOMPARE(refused.error.type(), QSqlError::StatementError);
    QVERIFY(!refused);
    QVERIFY(!query.update(QStringLiteral("bulk_sample")).set(QStringLiteral("note"), QStringLiteral("BULK")).execute());
    QCOMPARE(marked(), 0);

    // ...and inside a transaction it is a failure like any other
    const auto result = query.transact([&]{
        QVERIFY(query.executeSql(QStringLiteral("INSERT INTO bulk_sample (label) VALUES ('D')")).isActive());
        QVERIFY(!query.update(QStringLiteral("bulk_sample")).set(QStringLiteral("note"), QStringLiteral("BULK")).execute());
    });
    QCOMPARE(result.status, QSqlBuilder::TransactionStatus::RolledBack);
    QCOMPARE(result.error.type(), QSqlError::StatementError);
    QCOMPARE(query.select(QStringLiteral("bulk_sample"), {"id"}).execute().rows.count(), 3);

    // allRows() is the explicit way to rewrite the whole table
    const auto all = query.update(QStringLiteral("bulk_sample")).set(QStringLiteral("note"), QStringLiteral("BULK")).allRows().execute();
    QVERIFY(all.succeeded());
    QVERIFY(all);
    QCOMPARE(all.rowsAffected, 3);
    QCOMPARE(marked(), 3);

    // DELETE always takes a clause: an explicit one is the same opt-in
    const auto purged = query.deleteFrom(QStringLiteral("bulk_sample")).where(OP::Clause::trustedSql(QStringLiteral("1 = 1"))).execute();
    QVERIFY(purged.succeeded());
    QCOMPARE(purged.rowsAffected, 3);
    const auto left = query.select(QStringLiteral("bulk_sample"), {"id"}).execute();
    QVERIFY2(left, qPrintable(left.error.text()));
    QCOMPARE(left.rows.count(), 0);
}

void sqlbuilder_unit_test::test_write_result_distinguishes_zero_rows()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("CREATE TABLE count_sample (id INTEGER PRIMARY KEY, label TEXT NOT NULL)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO count_sample (label) VALUES ('ONE'), ('TWO')")));

    Query query(fixtureDatabase());

    // Zero rows affected is a success without an error, not a failure
    const auto none = query.update(QStringLiteral("count_sample")).set(QStringLiteral("label"), QStringLiteral("NONE"))
                          .where(OP::EQ(QStringLiteral("id"), -11))
                          .execute();
    QCOMPARE(none.status, QSqlBuilder::ExecutionResult::Status::Success);
    QCOMPARE(none.rowsAffected, 0);
    QVERIFY(!none.error.isValid());
    QVERIFY(none.succeeded());
    QVERIFY(none);
    QVERIFY(!query.hasError());

    QCOMPARE(query.update(QStringLiteral("count_sample")).set(QStringLiteral("label"), QStringLiteral("ONE"))
                 .where(OP::EQ(QStringLiteral("id"), 2))
                 .execute().rowsAffected, 1);

    // An error is not zero rows: the driver's error comes with it
    const auto failed = query.update(QStringLiteral("count_sample")).set(QStringLiteral("label"), typedNullString())
                            .where(OP::EQ(QStringLiteral("id"), 1))
                            .execute();
    QCOMPARE(failed.status, QSqlBuilder::ExecutionResult::Status::ExecError);
    QCOMPARE(failed.rowsAffected, -1);
    QVERIFY(failed.error.isValid());
    QVERIFY(!failed.succeeded());
    QVERIFY(!failed);
    QCOMPARE(query.lastError().text(), failed.error.text());
    QCOMPARE(query.select(QStringLiteral("count_sample"), {QStringLiteral("label")})
                 .where(OP::EQ(QStringLiteral("id"), 1))
                 .execute().rows.first().value(QStringLiteral("label")).toString(),
             QStringLiteral("ONE"));

    // a builder retained from a temporary Query has no Query left to ask for lastError()
    auto retained = Query(fixtureDatabase())
                        .deleteFrom(QStringLiteral("count_sample")).where(OP::EQ(QStringLiteral("id"), -11));
    const auto deleted = std::move(retained).execute();
    QCOMPARE(deleted.status, QSqlBuilder::ExecutionResult::Status::Success);
    QCOMPARE(deleted.rowsAffected, 0);
    QVERIFY(!deleted.error.isValid());
}

void sqlbuilder_unit_test::test_select_result_distinguishes_empty_from_failure()
{
    using Status = QSqlBuilder::ExecutionResult::Status;
    using QSqlBuilder::SelectResult;
    SKIP_WITHOUT_SQLITE();

    // A result is no container and no scalar: its rows are read through `rows` alone
    static_assert(!std::is_convertible_v<SelectResult, QVariantList>);
    static_assert(!std::is_convertible_v<SelectResult, QVariantMap>);
    static_assert(!std::is_convertible_v<SelectResult, bool>);
    static_assert(std::is_constructible_v<bool, const SelectResult&>);
    static_assert(!std::is_invocable_v<Begins, SelectResult>);
    static_assert(!std::is_invocable_v<SubscriptOf, SelectResult, int>);

    Query query(fixtureDatabase());

    // Nothing matches: the statement ran, so this is a success with no rows and no error
    const auto none = query.select(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::EQ(QStringLiteral("_id"), -11)).execute();
    QCOMPARE(none.status, Status::Success);
    QVERIFY(none.rows.isEmpty());
    QVERIFY(!none.error.isValid());
    QVERIFY(none.succeeded());
    QVERIFY(none);
    QVERIFY(!query.hasError());

    // LIMIT 1 is a collection of at most one row, never a scalar: with a row, and without
    const auto one = query.select(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::GT(QStringLiteral("_id"), 3)).limit(1).execute();
    QVERIFY(one);
    QCOMPARE(one.rows.count(), 1);
    const auto noOne = query.select(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::EQ(QStringLiteral("_id"), -11)).limit(1).execute();
    QVERIFY(noOne);
    QVERIFY(noOne.rows.isEmpty());

    // An unknown column: the driver's error, which it reports when preparing or when
    // executing; the rows are as absent as above, and only the result tells the two apart
    const auto missing = query.select(TARGET_TABLE, {QStringLiteral("no_such_column")}).execute();
    QVERIFY(!missing);
    QVERIFY(missing.status == Status::PrepareError || missing.status == Status::ExecError);
    QVERIFY(missing.rows.isEmpty());
    QVERIFY(missing.error.isValid());
    QCOMPARE(query.lastError().text(), missing.error.text());

    // A statement the library refuses: nothing reaches the driver, and the reason is the build's
    const auto duplicate = query.select(QSqlBuilder::TableRef(TARGET_TABLE),
                                        {QSqlBuilder::ColumnRef(QStringLiteral("_id")),
                                         QSqlBuilder::RawSql(QStringLiteral("0")).as(QStringLiteral("_id"))})
                               .execute();
    QCOMPARE(duplicate.status, Status::CompileError);
    QVERIFY(duplicate.rows.isEmpty());
    QCOMPARE(query.lastError().databaseText(), duplicate.error.databaseText());
    QVERIFY(duplicate.error.databaseText().contains(QStringLiteral("Duplicate SELECT result name")));

    // ...and one attempted after its transaction has failed: not sent, and the result says so
    const auto transaction = query.transact([&] {
        query.executeSql(QStringLiteral(
            "INSERT INTO some_object (_otype, guid, name) VALUES (9, NULL, 'TRX_SELECT')"));
        QVERIFY(query.hasError());

        const auto refused = query.select(TARGET_TABLE, {QStringLiteral("_id")}).execute();
        QCOMPARE(refused.status, Status::TransactionFailed);
        QVERIFY(refused.rows.isEmpty());
        QVERIFY(refused.error.isValid());
    });
    QCOMPARE(transaction.status, QSqlBuilder::TransactionStatus::RolledBack);
    const auto rolledBack = query.select(TARGET_TABLE, {QStringLiteral("_id")})
                                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_SELECT")))
                                .execute();
    QVERIFY(rolledBack);
    QVERIFY(rolledBack.rows.isEmpty());
}

void sqlbuilder_unit_test::test_transact_takes_named_and_temporary_callbacks()
{
    SKIP_WITHOUT_SQLITE();

    Query query(fixtureDatabase());
    const auto count = [&](const QString& name) {
        return query.select(TARGET_TABLE, {QStringLiteral("_id")})
            .where(OP::EQ(QStringLiteral("name"), name))
            .execute().rows.count();
    };

    // A named lambda runs as it is, and again: it is not moved from
    const auto write = [&] {
        query.executeSql(QStringLiteral(
            "INSERT INTO some_object (_otype, guid, name) VALUES (81, 'GUID_NAMED', 'TRX_CALLBACK')"));
        QVERIFY(!query.hasError());
    };
    QVERIFY(query.transact(write).committed());
    QVERIFY(query.transact(write).committed());
    QCOMPARE(count(QStringLiteral("TRX_CALLBACK")), 2);

    // A named std::function, an lvalue
    const std::function<void()> function = write;
    QVERIFY(query.transact(function).committed());
    QCOMPARE(count(QStringLiteral("TRX_CALLBACK")), 3);

    // A temporary
    QVERIFY(query.transact([&] { write(); }).committed());
    QCOMPARE(count(QStringLiteral("TRX_CALLBACK")), 4);

    // Whatever the callable, a failure in it still rolls the transaction back
    const auto failing = [&] {
        query.executeSql(QStringLiteral(
            "INSERT INTO some_object (_otype, guid, name) VALUES (82, NULL, 'TRX_CALLBACK_BAD')"));
    };
    const auto rollback = query.transact(failing);
    QCOMPARE(rollback.status, QSqlBuilder::TransactionStatus::RolledBack);
    QVERIFY(rollback.error.isValid());
    QVERIFY(!rollback.rollbackError.isValid());
    QVERIFY(!rollback);
    QCOMPARE(count(QStringLiteral("TRX_CALLBACK_BAD")), 0);
}

void sqlbuilder_unit_test::test_legacy_entry_points_removed()
{
    // Step 3 of #27: execute() is the one way to run a statement, and nothing of the old
    // names is left to call or read, on any builder
    static_assert(!std::is_invocable_v<Performs, Selector>);
    static_assert(!std::is_invocable_v<Performs, Updater>);
    static_assert(!std::is_invocable_v<Performs, Deleter>);
    static_assert(!std::is_invocable_v<Performs, RowInserter>);
    static_assert(!std::is_invocable_v<Performs, QSqlBuilder::TypedRowInserter<int>>);
    static_assert(!std::is_invocable_v<RawSqlOf, Query, QString>);
    static_assert(!std::is_invocable_v<TransactionOf, Query, std::function<void()>>);
    static_assert(!std::is_invocable_v<GeneratedIdOf, QSqlBuilder::InsertResult>);

    // ...and what replaced them is there, each statement with the result that is its own
    static_assert(std::is_same_v<std::invoke_result_t<Executes, Selector>, QSqlBuilder::SelectResult>);
    static_assert(std::is_same_v<std::invoke_result_t<Executes, Updater>, QSqlBuilder::ExecutionResult>);
    static_assert(std::is_same_v<std::invoke_result_t<Executes, Deleter>, QSqlBuilder::ExecutionResult>);
    static_assert(std::is_same_v<std::invoke_result_t<Executes, RowInserter>, QSqlBuilder::InsertResult>);
}

void sqlbuilder_unit_test::test_table_bound_api_removed()
{
    // Step 4 of #27: a Query is a connection and names no table. What bound it to one
    // is gone: the table and key arguments, the overloads that took the table from it,
    // the metadata getters, and every constructor of a builder that took a Query pointer
    // or SQL
    static_assert(!std::is_constructible_v<Query, QSqlDatabase, QString>);
    static_assert(!std::is_constructible_v<Query, QSqlDatabase, QSqlBuilder::Dialect, QString>);
    static_assert(std::is_constructible_v<Query, QSqlDatabase>);
    static_assert(std::is_constructible_v<Query, QSqlDatabase, QSqlBuilder::Dialect>);

    static_assert(!std::is_invocable_v<Selects, Query>);
    static_assert(!std::is_invocable_v<Selects, Query, QStringList>);
    static_assert(std::is_invocable_v<Selects, Query, QString, QStringList>);
    // ...and with update(map) gone, update() is a pair of overloads, like deleteFrom(): a
    // string or a reference, a declared table by its conversion. The predicate overload of
    // delete_() took its table from the Query, and the name went with it: the old spelling
    // is unavailable for a reference and for a declared table alike
    static_assert(!std::is_invocable_v<Updates, Query, QVariantMap>);
    static_assert(std::is_invocable_v<Updates, Query, QString>);
    static_assert(std::is_invocable_v<Updates, Query, QSqlBuilder::TableRef>);
    static_assert(std::is_invocable_v<Updates, Query, Users>);
    static_assert(!std::is_invocable_v<Deletes, Query>);
    static_assert(!std::is_invocable_v<Deletes, Query, OP::Clause>);
    static_assert(!std::is_invocable_v<Deletes, Query, QSqlBuilder::TableRef>);
    static_assert(!std::is_invocable_v<Deletes, Query, Users>);
    static_assert(std::is_invocable_v<DeleteFroms, Query, QString>);
    static_assert(std::is_invocable_v<DeleteFroms, Query, QSqlBuilder::TableRef>);
    static_assert(std::is_invocable_v<DeleteFroms, Query, Users>);

    static_assert(!std::is_invocable_v<TableNameOf, Query>);
    static_assert(!std::is_invocable_v<ColumnNamesOf, Query>);
    static_assert(!std::is_invocable_v<PrimaryKeyNameOf, Query>);
    static_assert(!std::is_invocable_v<TableColumnNamesOf, Query, QString>);

    static_assert(!std::is_constructible_v<Selector, const Query*, QStringList>);
    static_assert(!std::is_constructible_v<Inserter, const Query*, QStringList>);
    static_assert(!std::is_constructible_v<Deleter, const Query*, OP::Clause>);
    static_assert(!std::is_constructible_v<Updater, const Query*, QVariantMap>);

    // ...and the offline constructors take identifiers or references, never SQL
    static_assert(!std::is_constructible_v<Inserter, QString, QStringList, QString>);
    static_assert(!std::is_constructible_v<Updater, QString, QVariantMap>);
    static_assert(!std::is_constructible_v<Deleter, QString, OP::Clause>);
    static_assert(std::is_constructible_v<Selector, QString, QStringList>);
    static_assert(std::is_constructible_v<Inserter, QString, QStringList>);
    static_assert(std::is_constructible_v<Updater, QSqlBuilder::TableRef>);
    static_assert(std::is_constructible_v<Deleter, QSqlBuilder::TableRef>);
}

void sqlbuilder_unit_test::test_clause_moves()
{
    // Step 5 of #27: a Clause moves for real, a moved-from one is empty by definition, and
    // where() takes a clause by value everywhere, as having() and join() do
    using namespace QSqlBuilder;

    static_assert(std::is_nothrow_move_constructible_v<OP::Clause> && std::is_nothrow_move_assignable_v<OP::Clause>);
    static_assert(std::is_copy_constructible_v<OP::Clause> && std::is_copy_assignable_v<OP::Clause>);

    // The parameter is OP::Clause itself on every builder that takes a clause: a named one
    // binds without std::move, and the builder stays rvalue-only
    static_assert(std::is_same_v<decltype(&Selector::where), Selector (Selector::*)(OP::Clause) &&>);
    static_assert(std::is_same_v<decltype(&Selector::having), Selector (Selector::*)(OP::Clause) &&>);
    static_assert(std::is_same_v<decltype(&Selector::join),
                                 Selector (Selector::*)(TableRef, OP::Clause, Join) &&>);
    static_assert(std::is_same_v<decltype(&Deleter::where), Deleter (Deleter::*)(OP::Clause) &&>);
    static_assert(std::is_same_v<decltype(&Updater::where), Updater (Updater::*)(OP::Clause) &&>);
    static_assert(std::is_invocable_v<Wheres, Selector, OP::Clause&>);
    static_assert(std::is_invocable_v<Wheres, Deleter, OP::Clause&>);
    static_assert(std::is_invocable_v<Wheres, Updater, OP::Clause&>);
    static_assert(!std::is_invocable_v<Wheres, Deleter&, OP::Clause>);
    static_assert(!std::is_invocable_v<Wheres, Updater&, OP::Clause>);

    // Aggregate detection is the builders' business now
    static_assert(!std::is_invocable_v<AsksAggregate, OP::Clause>);

    const auto refusal = [](const QSqlBuilder::CompilationResult& result) {
        const auto* error = std::get_if<QSqlBuilder::CompileError>(&result);
        return error && error->message.contains(QStringLiteral("moved from"));
    };

    // A move hands the predicate over; the source builds nothing from then on
    auto clause = OP::EQ("id", 42);
    const auto moved = std::move(clause);
    compareStatement(moved.build(), QStringLiteral("\"id\" = ?"), {42});
    QVERIFY2(refusal(clause.build()), "a moved-from clause still built its predicate");

    // ...and nothing made of it does either: whichever side it takes, under NOT, AND or OR
    const auto other = OP::NEQ("name", "x");
    QVERIFY2(refusal((!clause).build()), "NOT of an empty clause compiled");
    QVERIFY2(refusal((clause && other).build()), "an empty clause AND x compiled");
    QVERIFY2(refusal((other && clause).build()), "x AND an empty clause compiled");
    QVERIFY2(refusal((clause || other).build()), "an empty clause OR x compiled");
    QVERIFY2(refusal((other || clause).build()), "x OR an empty clause compiled");
    QVERIFY2(refusal((!(clause || other) && other).build()), "an empty clause two levels down compiled");
    compareStatement(other.build(), QStringLiteral("\"name\" != ?"), {QStringLiteral("x")});

    // Empty is good again once assigned to, by copy or by move; copied, it is an empty copy
    const auto fresh = OP::GT("id", 7);
    const auto copy = clause;
    QVERIFY2(refusal(copy.build()), "a copy of an empty clause built something");
    clause = fresh;
    compareStatement(clause.build(), QStringLiteral("\"id\" > ?"), {7});
    compareStatement(fresh.build(), QStringLiteral("\"id\" > ?"), {7});
    clause = OP::LT("id", 9);
    compareStatement(clause.build(), QStringLiteral("\"id\" < ?"), {9});

    // Every place a clause goes refuses an empty one at build, and the refusal names the cause:
    // the WHERE of a SELECT, an UPDATE and a DELETE, the ON of a JOIN, and HAVING
    const auto users = TableRef("users");
    const auto roles = TableRef("roles");
    const auto lost = emptyClause();
    QVERIFY2(refusal(Selector(users, {users["id"]}).where(lost).build()), "the WHERE of a SELECT took an empty clause");
    QVERIFY2(refusal(Updater(users).set("name", "x").where(lost).build()), "the WHERE of an UPDATE took an empty clause");
    QVERIFY2(refusal(Deleter(users).where(lost).build()), "the WHERE of a DELETE took an empty clause");
    QVERIFY2(refusal(Selector(users, {users["id"]}).join(roles, lost).build()), "a JOIN ON predicate took an empty clause");
    QVERIFY2(refusal(Selector(users, {users["id"]}).groupBy(users["id"]).having(lost).build()), "HAVING took an empty clause");

    // A named clause given as it is, without std::move, is copied: it serves every consumer
    // twice over and builds what it built at first
    auto named = OP::EQ("id", 1);
    for (int round = 0; round < 2; ++round)
    {
        compareStatement(Selector(users, {users["id"]}).where(named).build(),
                         QStringLiteral("SELECT \"users\".\"id\" FROM \"users\" WHERE \"id\" = ?;"), {1});
        compareStatement(Updater(users).set("name", "x").where(named).build(),
                         QStringLiteral("UPDATE \"users\" SET \"name\" = ? WHERE \"id\" = ?;"), {QStringLiteral("x"), 1});
        compareStatement(Deleter(users).where(named).build(),
                         QStringLiteral("DELETE FROM \"users\" WHERE \"id\" = ?;"), {1});
        compareStatement(Selector(users, {users["id"]}).join(roles, named).build(),
                         QStringLiteral("SELECT \"users\".\"id\" FROM \"users\" INNER JOIN \"roles\" ON \"id\" = ?;"), {1});
        compareStatement(Selector(users, {users["id"]}).groupBy(users["id"]).having(named).build(),
                         QStringLiteral("SELECT \"users\".\"id\" FROM \"users\" GROUP BY \"users\".\"id\" HAVING \"id\" = ?;"), {1});
    }
    compareStatement(named.build(), QStringLiteral("\"id\" = ?"), {1});
}

void sqlbuilder_unit_test::test_empty_clause_never_runs()
{
    // Step 5 of #27: a predicate lost to a move never leaves a statement running without it,
    // in any of the five places a clause goes, alone or inside a compound condition
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    using Status = ExecutionResult::Status;

    QVERIFY(exec(QStringLiteral("CREATE TABLE clause_guard (id INTEGER PRIMARY KEY, tag TEXT NOT NULL)")));
    QVERIFY(exec(QStringLiteral("CREATE TABLE clause_guard_ref (id INTEGER PRIMARY KEY, ref INTEGER NOT NULL)")));
    QVERIFY(exec(QStringLiteral("INSERT INTO clause_guard VALUES (1, 'KEEP'), (2, 'KEEP'), (3, 'KEEP'), (4, 'KEEP')")));
    QVERIFY(exec(QStringLiteral("INSERT INTO clause_guard_ref VALUES (10, 3), (11, 3)")));

    Query query(fixtureDatabase());
    const TableRef table("clause_guard");
    const TableRef ref("clause_guard_ref");
    const QString keep = QStringLiteral("KEEP");
    const QString moved = QStringLiteral("MOVED");

    // The rows there are, and how many carry a tag; -1 when the SELECT itself failed
    const auto rowCount = [&] {
        const auto all = query.select(table, {table["id"]}).execute();
        return all.succeeded() ? all.rows.count() : -1;
    };
    const auto tagged = [&](const QString& tag) {
        const auto rows = query.select(table, {table["id"]}).where(OP::EQ("tag", tag)).execute();
        return rows.succeeded() ? rows.rows.count() : -1;
    };
    // A statement refused for its empty clause: a compile error naming the cause
    const auto refused = [&](const auto& result) {
        return result.status == Status::CompileError
            && result.error.databaseText().contains(QStringLiteral("moved from"));
    };

    // The WHERE of a SELECT
    {
        auto clause = OP::EQ("tag", keep);
        const auto first = query.select(table, {table["id"]}).where(std::move(clause)).execute();
        QVERIFY2(first.succeeded(), qPrintable(first.error.text()));
        QCOMPARE(first.rows.count(), 4);
        const auto second = query.select(table, {table["id"]}).where(std::move(clause)).execute();
        QVERIFY2(refused(second), qPrintable(second.error.text()));
        QVERIFY(second.rows.isEmpty());
    }

    // The WHERE of an UPDATE: the second one writes nothing
    {
        auto clause = OP::EQ("id", 1);
        const auto first = query.update(table).set("tag", moved).where(std::move(clause)).execute();
        QVERIFY2(first.succeeded(), qPrintable(first.error.text()));
        QCOMPARE(first.rowsAffected, 1);
        const auto second = query.update(table).set("tag", moved).where(std::move(clause)).execute();
        QVERIFY2(refused(second), qPrintable(second.error.text()));
        QCOMPARE(second.rowsAffected, -1);
        QCOMPARE(tagged(moved), 1);
    }

    // The WHERE of a DELETE: the second one removes nothing
    {
        auto clause = OP::EQ("id", 2);
        const auto first = query.deleteFrom(table).where(std::move(clause)).execute();
        QVERIFY2(first.succeeded(), qPrintable(first.error.text()));
        QCOMPARE(first.rowsAffected, 1);
        const auto second = query.deleteFrom(table).where(std::move(clause)).execute();
        QVERIFY2(refused(second), qPrintable(second.error.text()));
        QCOMPARE(second.rowsAffected, -1);
        QCOMPARE(rowCount(), 3);
    }

    // The ON predicate of a JOIN: the second one selects nothing, and no Cartesian product
    {
        auto on = ref["ref"] == table["id"];
        const auto first = query.select(table, {table["id"]}).join(ref, std::move(on)).execute();
        QVERIFY2(first.succeeded(), qPrintable(first.error.text()));
        QCOMPARE(first.rows.count(), 2);
        const auto second = query.select(table, {table["id"]}).join(ref, std::move(on)).execute();
        QVERIFY2(refused(second), qPrintable(second.error.text()));
        QVERIFY(second.rows.isEmpty());
    }

    // HAVING, over groups as the engines take it: SQLite before 3.39 wants a GROUP BY first.
    // The groups are one retagged row and two kept ones, so the count above one selects one
    {
        auto having = COUNT() > 1;
        const auto grouped = [&] {
            return query.select(table, {table["tag"], RawSql("COUNT(*)").as("total")}).groupBy(table["tag"]);
        };
        const auto first = grouped().having(std::move(having)).execute();
        QVERIFY2(first.succeeded(), qPrintable(first.error.text()));
        QCOMPARE(first.rows.count(), 1);
        QCOMPARE(first.rows.first().value("tag").toString(), keep);
        const auto second = grouped().having(std::move(having)).execute();
        QVERIFY2(refused(second), qPrintable(second.error.text()));
        QVERIFY(second.rows.isEmpty());
    }

    // A later where() replaces the predicate. Given an empty one it replaces it with the
    // refusal: not with the predicate that was there, and not with none
    {
        auto empty = emptyClause();
        const auto updated = query.update(table).set("tag", moved).where(OP::EQ("id", 3)).where(std::move(empty)).execute();
        QVERIFY2(refused(updated), qPrintable(updated.error.text()));
        QCOMPARE(updated.rowsAffected, -1);
        QCOMPARE(tagged(moved), 1);
        const auto deleted = query.deleteFrom(table).where(OP::EQ("id", 3)).where(std::move(empty)).execute();
        QVERIFY2(refused(deleted), qPrintable(deleted.error.text()));
        QCOMPARE(deleted.rowsAffected, -1);
        QCOMPARE(rowCount(), 3);
        const auto selected = query.select(table, {table["id"]}).where(OP::EQ("id", 3)).where(std::move(empty)).execute();
        QVERIFY2(refused(selected), qPrintable(selected.error.text()));
        QVERIFY(selected.rows.isEmpty());
    }

    // Inside a compound condition, under OR, AND and NOT, nothing runs either: neither the
    // half that survived nor the whole table
    {
        auto clause = emptyClause();
        const auto widened = query.deleteFrom(table).where(std::move(clause) || OP::EQ("id", 3)).execute();
        QVERIFY2(refused(widened), qPrintable(widened.error.text()));
        QCOMPARE(widened.rowsAffected, -1);
        const auto narrowed = query.update(table).set("tag", moved).where(OP::EQ("id", 3) && std::move(clause)).execute();
        QVERIFY2(refused(narrowed), qPrintable(narrowed.error.text()));
        QCOMPARE(narrowed.rowsAffected, -1);
        const auto inverted = query.deleteFrom(table).where(!std::move(clause)).execute();
        QVERIFY2(refused(inverted), qPrintable(inverted.error.text()));
        QCOMPARE(inverted.rowsAffected, -1);
        QCOMPARE(rowCount(), 3);
        QCOMPARE(tagged(moved), 1);
    }

    // Assigned to, the same clause is good again, and runs
    {
        auto clause = emptyClause();
        clause = OP::EQ("id", 3);
        const auto deleted = query.deleteFrom(table).where(std::move(clause)).execute();
        QVERIFY2(deleted.succeeded(), qPrintable(deleted.error.text()));
        QCOMPARE(deleted.rowsAffected, 1);
    }

    // What is left is what the statements that ran wrote: row 1 retagged, row 4 as it was
    QCOMPARE(rowCount(), 2);
    QCOMPARE(tagged(moved), 1);
    QCOMPARE(tagged(keep), 1);
}

void sqlbuilder_unit_test::test_logging_categories()
{
    // Step 5 of #27: SQL logging is a QLoggingCategory, off until a rule turns it on, and it
    // logs the template alone; the transaction diagnostics have a category of their own
    SKIP_WITHOUT_SQLITE();
    using namespace QSqlBuilder;
    if (!qgetenv("QT_LOGGING_RULES").isEmpty())
        QSKIP("QT_LOGGING_RULES is set here: the rules in force are not the defaults under test");

    Query query(fixtureDatabase());
    const QString secret = QStringLiteral("BOUND-VALUE-7f3a9c");
    // What the library sends: the four compiled statements and the two forms of raw SQL. The
    // row the INSERT puts in is the one the UPDATE changes and the DELETE takes out again
    const auto send = [&] {
        query.select(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::EQ("name", secret)).execute();
        query.insert(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
            .values({71, secret, secret}).execute();
        query.update(TARGET_TABLE).set("descr", secret).where(OP::EQ("name", secret)).execute();
        query.deleteFrom(TARGET_TABLE).where(OP::EQ("name", secret)).execute();
        query.executeSql(QStringLiteral("SELECT _id FROM some_object WHERE _otype = 71"));
        query.executeSql(QStringLiteral("SELECT _id FROM some_object WHERE name = ?"), {secret});
    };
    const auto templateOf = [](const CompilationResult& result) {
        if (const auto* compiled = std::get_if<CompiledQuery>(&result))
            return compiled->sql();
        return QStringLiteral("not compiled: ") + std::get<CompileError>(result).message;
    };
    const TableRef table(TARGET_TABLE);
    const Dialect sqlite = Dialect::SQLite;
    const QStringList templates{
        templateOf(Selector(TARGET_TABLE, {QStringLiteral("_id")}).where(OP::EQ("name", secret)).build(sqlite)),
        templateOf(Inserter(TARGET_TABLE, {QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                       .values({71, secret, secret}).build(sqlite)),
        templateOf(Updater(table).set("descr", secret).where(OP::EQ("name", secret)).build(sqlite)),
        templateOf(Deleter(table).where(OP::EQ("name", secret)).build(sqlite)),
        QStringLiteral("SELECT _id FROM some_object WHERE _otype = 71"),
        QStringLiteral("SELECT _id FROM some_object WHERE name = ?"),
    };

    // Off by default: the global setter is gone, and no rule is set
    {
        const MessageCapture capture;
        send();
        QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
        QVERIFY(MessageCapture::messages.isEmpty());
    }

    // A rule turns it on: each statement logs its template once, as it is written, and none
    // of the bound values is in it
    {
        const LoggingRules rules(QStringLiteral("qsqlbuilder.sql.debug=true"));
        const MessageCapture capture;
        send();
        QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
        QCOMPARE(MessageCapture::textsOf("qsqlbuilder.sql"), templates);
        QCOMPARE(MessageCapture::messages.size(), templates.size());
        for (const MessageCapture::Message& message : MessageCapture::messages)
        {
            QCOMPARE(message.type, QtDebugMsg);
            QVERIFY2(!message.text.contains(secret), "a bound value was logged");
        }
    }

    // ...and a rule turns it off again, under the prefix of the library
    {
        const LoggingRules rules(QStringLiteral("qsqlbuilder.*.debug=false"));
        const MessageCapture capture;
        send();
        QVERIFY(MessageCapture::messages.isEmpty());
    }

    // The transaction diagnostic goes to its own category, as a warning that is on by default
    QVERIFY(!addConnection(QStringLiteral("log_broken"), databaseFile()).isEmpty());
    RemoveConnection remove(QStringLiteral("log_broken"));
    {
        QSqlDatabase db = QSqlDatabase::database(QStringLiteral("log_broken"), false);
        Query broken(db);
        QVERIFY(db.open());
        const auto failsRollback = [&] {
            db.close();
            throw std::runtime_error("boom");
        };
        {
            const LoggingRules rules(QStringLiteral("qsqlbuilder.sql.debug=true"));
            const MessageCapture capture;
            QVERIFY_EXCEPTION_THROWN(broken.transact(failsRollback), std::runtime_error);
            QCOMPARE(MessageCapture::textsOf("qsqlbuilder.transaction"),
                     QStringList{QStringLiteral("ROLLBACK failed after an exception: "
                                                "database connection is not open QSqlBuilder::Query")});
            QCOMPARE(MessageCapture::messages.size(), 1);
            QCOMPARE(MessageCapture::messages.first().type, QtWarningMsg);
        }
        QVERIFY(db.open());

        // ...which its own rule silences
        {
            const LoggingRules rules(QStringLiteral("qsqlbuilder.transaction.warning=false"));
            const MessageCapture capture;
            QVERIFY_EXCEPTION_THROWN(broken.transact(failsRollback), std::runtime_error);
            QVERIFY(MessageCapture::messages.isEmpty());
        }
        QVERIFY(db.open());
    }
}

void sqlbuilder_unit_test::test_builders_move_noexcept()
{
    // Step 5 of #27: a builder is move-only, its moves are noexcept by type, and the fluent
    // calls stay rvalue-qualified and hand the builder back by value
    using namespace QSqlBuilder;

    // What a builder moves: the shared pointer to the context and the unique pointer to its
    // private state, which move without throwing whatever the state holds. The state itself is
    // not moved, so nothing is asked of it
    static_assert(std::is_nothrow_move_constructible_v<std::shared_ptr<QueryContext>>
                  && std::is_nothrow_move_assignable_v<std::shared_ptr<QueryContext>>);
    static_assert(std::is_nothrow_move_constructible_v<std::unique_ptr<QueryContext>>
                  && std::is_nothrow_move_assignable_v<std::unique_ptr<QueryContext>>);

    static_assert(movesCleanly<Query>);
    static_assert(movesCleanly<Selector> && movesCleanly<Inserter> && movesCleanly<RowInserter>);
    static_assert(movesCleanly<Deleter> && movesCleanly<Updater>);
    static_assert(movesCleanly<TypedInserter<int>> && movesCleanly<TypedRowInserter<int>>);
    static_assert(movesCleanly<TypedInserter<QString, bool, qlonglong>>
                  && movesCleanly<TypedRowInserter<QString, bool, qlonglong>>);

    // The fluent calls take the builder as an rvalue and return it by value
    static_assert(std::is_same_v<std::invoke_result_t<Wheres, Selector, OP::Clause>, Selector>);
    static_assert(std::is_same_v<std::invoke_result_t<Wheres, Deleter, OP::Clause>, Deleter>);
    static_assert(std::is_same_v<std::invoke_result_t<Wheres, Updater, OP::Clause>, Updater>);
    static_assert(std::is_same_v<std::invoke_result_t<RvalueHavings, Selector, OP::Clause>, Selector>);
    static_assert(std::is_same_v<std::invoke_result_t<RvalueSorts, Selector, ColumnRef, Order>, Selector>);
    static_assert(std::is_same_v<std::invoke_result_t<Values, Inserter, QVariantList>, RowInserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Values, RowInserter, QVariantList>, RowInserter>);
    static_assert(std::is_same_v<std::invoke_result_t<Returns, RowInserter, QStringList>, RowInserter>);

    // A moved builder carries its statement whole: the context and the state both
    auto source = Selector("sample", {"id"}).where(OP::EQ("id", 7)).limit(3);
    const auto moved = std::move(source);
    compareStatement(moved.build(), QStringLiteral(
        "SELECT \"sample\".\"id\" FROM \"sample\" WHERE \"id\" = ? LIMIT ?;"), {7, 3});
}

QTEST_MAIN(sqlbuilder_unit_test)

#include "tst_unit.moc"
