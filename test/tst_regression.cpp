#include <QtTest>

#include <QDate>
#include <QDateTime>
#include <QMetaType>
#include <QSqlDatabase>
#include <QSqlDriver>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTime>
#include <QUuid>
#include <QVariant>
#include <QVersionNumber>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>
#include <variant>

#include "CompiledQuery.h"
#include "Deleter.h"
#include "Inserter.h"
#include "Query.h"
#include "Selector.h"
#include "Updater.h"
#include "Where.h"

/*
 * Regression suite (issue #15): data-driven checks that the compiled
 * statement and the prepared CRUD paths keep their exact SQL, their ordered
 * typed bindings and their value fidelity.
 *
 * 1. Exact SQL and binding order for nested clauses, UPDATE+WHERE,
 *    multi-row INSERT, LIMIT/OFFSET and DELETE, plus a proof that the
 *    comparison itself rejects an intentionally wrong binding order.
 * 2. Compile-level value fidelity without any database: every QVariant
 *    stays a bound parameter with its original type, typed SQL NULL
 *    included; no data value ever reaches the SQL text.
 * 3. Engine round-trips through the prepared CRUD paths: insert, select by
 *    key and by value, update, delete for every value case, multi-row
 *    INSERT, UPDATE+WHERE binding order and nested clause grouping.
 *
 * Engines: a disposable SQLite file in a temporary directory runs by
 * default. The PostgreSQL and SQL Server rows are opt-in: they skip with a
 * message unless QSQLBUILDER_TEST_PG* or QSQLBUILDER_TEST_MSSQL_ODBC/
 * QSQLBUILDER_TEST_MSSQL_DB point at dedicated disposable qsqlbuilder*
 * databases (see README), and the suite only creates and drops its own
 * uniquely named tables. No real user database is touched.
 */

namespace
{

class UnknownDbmsDriver final : public QSqlDriver
{
public:
    bool hasFeature(DriverFeature) const override { return false; }
    QSqlResult* createResult() const override { return nullptr; }
    void close() override { setOpen(false); }

    bool open(const QString&, const QString&, const QString&, const QString&, int, const QString&) override
    {
        setOpen(true);
        return true;
    }
};

// A typed SQL NULL: the binding keeps the column's type instead of
// degrading to an invalid QVariant.
QVariant nullString()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QString>());
#else
    return QVariant(QVariant::String);
#endif
}

QVariant nullByteArray()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QByteArray>());
#else
    return QVariant(QVariant::ByteArray);
#endif
}

QVariant nullDate()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QDate>());
#else
    return QVariant(QVariant::Date);
#endif
}

QVariant nullTime()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QTime>());
#else
    return QVariant(QVariant::Time);
#endif
}

QVariant nullDateTime()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QDateTime>());
#else
    return QVariant(QVariant::DateTime);
#endif
}

QVariant nullBool()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<bool>());
#else
    return QVariant(QVariant::Bool);
#endif
}

QVariant nullLongLong()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<qlonglong>());
#else
    return QVariant(QVariant::LongLong);
#endif
}

QString typeNameOf(const QVariant& value)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QString::fromLatin1(QMetaType(value.userType()).name());
#else
    return QString::fromLatin1(QMetaType::typeName(value.userType()));
#endif
}

QString displayOf(const QVariant& value)
{
    if (value.isNull())
        return QStringLiteral("NULL");
    if (value.userType() == int(QMetaType::QByteArray))
        return QString::fromLatin1(value.toByteArray().toHex());
    return value.toString();
}

struct StatementExpectation
{
    QString sql;
    QVariantList bindings;
};

// The single comparison behind every exact-SQL and binding-order assertion
// below: SQL text, binding count, and per binding position the type, the
// null flag and the value. QVariant::operator== alone would coerce an int
// into a 64-bit binding, so the type is checked explicitly.
bool matchesStatement(const QSqlBuilder::CompilationResult& result, const QString& sql,
                      const QVariantList& bindings, QString* why)
{
    const auto* compiled = std::get_if<QSqlBuilder::CompiledQuery>(&result);
    if (!compiled)
    {
        if (why) *why = QStringLiteral("statement did not compile: %1")
                             .arg(std::get_if<QSqlBuilder::CompileError>(&result)->message);
        return false;
    }
    if (compiled->sql() != sql)
    {
        if (why) *why = QStringLiteral("SQL mismatch:\n  actual:   %1\n  expected: %2")
                             .arg(compiled->sql(), sql);
        return false;
    }
    if (compiled->bindings().size() != bindings.size())
    {
        if (why) *why = QStringLiteral("binding count mismatch: actual %1, expected %2")
                             .arg(compiled->bindings().size()).arg(bindings.size());
        return false;
    }
    for (int i = 0; i < bindings.size(); ++i)
    {
        const QVariant& actual = compiled->bindings().at(i);
        const QVariant& expected = bindings.at(i);
        if (actual.userType() != expected.userType())
        {
            if (why) *why = QStringLiteral("binding %1: type mismatch: actual %2, expected %3")
                                 .arg(i).arg(typeNameOf(actual), typeNameOf(expected));
            return false;
        }
        if (actual.isNull() != expected.isNull())
        {
            if (why) *why = QStringLiteral("binding %1: null flag mismatch: actual %2, expected %3")
                                 .arg(i).arg(displayOf(actual), displayOf(expected));
            return false;
        }
        if (!actual.isNull() && !(actual == expected))
        {
            if (why) *why = QStringLiteral("binding %1: value or order mismatch: actual %2, expected %3")
                                 .arg(i).arg(displayOf(actual), displayOf(expected));
            return false;
        }
    }
    return true;
}

bool matchesStatement(const QSqlBuilder::CompilationResult& result, const StatementExpectation& expected,
                      QString* why)
{
    return matchesStatement(result, expected.sql, expected.bindings, why);
}

//--- statements whose SQL text and binding order are pinned exactly ---------

QSqlBuilder::CompilationResult buildSelectNestedWhere()
{
    return Selector("reg", {"a", "k"})
        .where((OP::EQ("a", QStringLiteral("O'Brien"))
                || !(OP::GT("b", QVariant::fromValue(qlonglong{5000000000}))
                     && OP::IN("c", QVariantList{2, nullString()})))
               && OP::IS_NULL("d"))
        .build();
}

StatementExpectation expectedSelectNestedWhere()
{
    return {QStringLiteral(
                "SELECT \"reg\".\"a\", \"reg\".\"k\" FROM \"reg\" "
                "WHERE ((\"a\" = ?) OR (NOT ((\"b\" > ?) AND (\"c\" IN (?, ?))))) AND (\"d\" IS NULL);"),
            QVariantList{QStringLiteral("O'Brien"), QVariant::fromValue(qlonglong{5000000000}), 2,
                         nullString()}};
}

QSqlBuilder::CompilationResult buildUpdateWhere()
{
    // SET bindings must precede WHERE bindings; the SET order is the map's
    // key order, not the insertion order
    return Updater("reg", {{"gamma", QByteArray::fromHex("00ff")},
                           {"alpha", QDate(2026, 12, 20)},
                           {"beta", true}})
        .where(OP::GE("k", QStringLiteral("m2")) && OP::NEQ("a", QVariant::fromValue(qlonglong{-1})))
        .build();
}

StatementExpectation expectedUpdateWhere()
{
    return {QStringLiteral("UPDATE reg SET \"alpha\" = ?, \"beta\" = ?, \"gamma\" = ? "
                           "WHERE (\"k\" >= ?) AND (\"a\" != ?);"),
            QVariantList{QDate(2026, 12, 20), true, QByteArray::fromHex("00ff"),
                         QStringLiteral("m2"), QVariant::fromValue(qlonglong{-1})}};
}

QSqlBuilder::CompilationResult buildMultiRowInsert()
{
    return Inserter("reg", {"k", "label", "amount"}, "id")
        .values({QStringLiteral("m1"), QStringLiteral("O'Brien"),
                 QVariant::fromValue(qlonglong{5000000000})})
        .values({QStringLiteral("m2"), QStringLiteral("r.id"), QVariant::fromValue(qlonglong{-1})})
        .values({QStringLiteral("m3"), QString(), 0})
        .build();
}

StatementExpectation expectedMultiRowInsert()
{
    return {QStringLiteral("INSERT INTO reg (k, label, amount) VALUES (?, ?, ?), (?, ?, ?), (?, ?, ?) "
                           "RETURNING id;"),
            QVariantList{QStringLiteral("m1"), QStringLiteral("O'Brien"),
                         QVariant::fromValue(qlonglong{5000000000}),
                         QStringLiteral("m2"), QStringLiteral("r.id"),
                         QVariant::fromValue(qlonglong{-1}),
                         QStringLiteral("m3"), QString(), 0}};
}

QSqlBuilder::CompilationResult buildSelectLimitOffset()
{
    return Selector("reg", {"a"})
        .limit(9)
        .offset(7)
        .where(OP::IN("k", QVariantList{QStringLiteral("m1"), QStringLiteral("m2")})
               || OP::LT("amount", QVariant::fromValue(qlonglong{-5})))
        .build();
}

StatementExpectation expectedSelectLimitOffset()
{
    return {QStringLiteral("SELECT \"reg\".\"a\" FROM \"reg\" "
                           "WHERE (\"k\" IN (?, ?)) OR (\"amount\" < ?) LIMIT ? OFFSET ?;"),
            QVariantList{QStringLiteral("m1"), QStringLiteral("m2"),
                         QVariant::fromValue(qlonglong{-5}), 9, 7}};
}

QSqlBuilder::CompilationResult buildDeleteCompound()
{
    return Deleter("reg", OP::EQ("k", QStringLiteral("m1"))
                          || OP::GT("amount", QVariant::fromValue(qlonglong{-2})))
        .build();
}

StatementExpectation expectedDeleteCompound()
{
    return {QStringLiteral("DELETE FROM reg WHERE (\"k\" = ?) OR (\"amount\" > ?);"),
            QVariantList{QStringLiteral("m1"), QVariant::fromValue(qlonglong{-2})}};
}

//--- the value cases: every type a caller can bind --------------------------

struct ValueCase
{
    const char* name;    // doubles as the unique key stored in the k column
    const char* column;
    QVariant value;
    QVariant second;     // the value the UPDATE step writes
};

QVector<ValueCase> valueCases()
{
    return {
        {"unicode", "label", QStringLiteral("\u041F\u0440\u0438\u0432\u0435\u0442, \u65E5\u672C\u8A9E, \u03A9\u03BC\u03B5\u03B3\u03B1"),
         QStringLiteral("\u0441\u0442\u0440\u043E\u043A\u0430 \u4E2D\u6587")},
        {"quotes", "label", QStringLiteral("O'Brien \"quoted\" 'single' \\backslash\\"),
         QStringLiteral("he said \"it's fine\"")},
        {"whitespace", "label", QStringLiteral("  \t\n padded \r\n "), QStringLiteral(" x ")},
        {"empty_string", "label", QStringLiteral(""), QStringLiteral("filled")},
        {"sqlish", "label", QStringLiteral("r.id ? :1 $1 -- ' ; DROP TABLE x;"),
         QStringLiteral("plain value")},
        {"blob_zeros", "payload", QByteArray::fromHex("004100ff00"), QByteArray::fromHex("ff00ee00")},
        {"blob_empty", "payload", QByteArray(""), QByteArray("y")},
        {"blob_quotes_zeros", "payload", QByteArray::fromHex("27002227ff"), QByteArray::fromHex("00")},
        {"null_label", "label", nullString(), QStringLiteral("filled")},
        {"null_payload", "payload", nullByteArray(), QByteArray("y")},
        {"null_day", "day", nullDate(), QDate(2000, 2, 29)},
        {"null_moment", "moment", nullTime(), QTime(12, 0, 0)},
        {"null_stamp", "stamp", nullDateTime(), QDateTime(QDate(2026, 3, 14), QTime(15, 9, 26))},
        {"null_flag", "flag", nullBool(), true},
        {"null_amount", "amount", nullLongLong(), QVariant::fromValue(qlonglong{42})},
        {"date", "day", QDate(2026, 12, 20), nullDate()},
        {"time", "moment", QTime(23, 59, 58, 997), QTime(0, 0, 1, 0)},
        {"datetime", "stamp", QDateTime(QDate(2026, 3, 14), QTime(15, 9, 26, 123)),
         QDateTime(QDate(1999, 12, 31), QTime(23, 59, 59, 999))},
        {"bool_true", "flag", true, false},
        {"bool_false", "flag", false, true},
        {"int64_beyond_int32", "amount", QVariant::fromValue(qlonglong{5000000000}),
         QVariant::fromValue(qlonglong{-5000000000})},
        {"int64_extremes", "amount", QVariant::fromValue(std::numeric_limits<qlonglong>::max()),
         QVariant::fromValue(std::numeric_limits<qlonglong>::min())},
        {"uint64_within_int64", "amount", QVariant::fromValue(qulonglong{5000000000}),
         QVariant::fromValue(qulonglong{7})},
    };
}

// Compare what the driver returned against what was bound, by the meaning
// of the column: engines hand back strings and integers for the same
// stored value, so the compile-level type checks are not repeated here.
bool roundTripValueEquals(const QString& column, const QVariant& expected, const QVariant& actual,
                          QString* why)
{
    const auto fail = [why](const QString& message) {
        if (why) *why = message;
        return false;
    };

    if (expected.isNull() != actual.isNull())
        return fail(QStringLiteral("null flag mismatch: stored %1, expected %2")
                        .arg(actual.isNull() ? QStringLiteral("NULL") : displayOf(actual),
                             expected.isNull() ? QStringLiteral("NULL") : displayOf(expected)));
    if (expected.isNull())
        return true; // a stored SQL NULL is all the engine can give back

    if (column == QStringLiteral("label"))
        return actual.toString() == expected.toString()
            || fail(QStringLiteral("string mismatch: stored \"%1\", expected \"%2\"")
                        .arg(actual.toString(), expected.toString()));
    if (column == QStringLiteral("payload"))
        return actual.toByteArray() == expected.toByteArray()
            || fail(QStringLiteral("blob mismatch: stored %1, expected %2")
                        .arg(QString::fromLatin1(actual.toByteArray().toHex()),
                             QString::fromLatin1(expected.toByteArray().toHex())));
    if (column == QStringLiteral("day"))
        return actual.toDate() == expected.toDate()
            || fail(QStringLiteral("date mismatch: stored %1, expected %2")
                        .arg(actual.toDate().toString(Qt::ISODate),
                             expected.toDate().toString(Qt::ISODate)));
    if (column == QStringLiteral("moment"))
        return actual.toTime() == expected.toTime()
            || fail(QStringLiteral("time mismatch: stored %1, expected %2")
                        .arg(actual.toTime().toString(Qt::ISODateWithMs),
                             expected.toTime().toString(Qt::ISODateWithMs)));
    if (column == QStringLiteral("stamp"))
    {
        // the wall clock is compared, not the engine's timezone rendering
        const QDateTime stored = actual.toDateTime();
        const QDateTime wanted = expected.toDateTime();
        return (stored.date() == wanted.date() && stored.time() == wanted.time())
            || fail(QStringLiteral("datetime mismatch: stored %1, expected %2")
                        .arg(stored.toString(Qt::ISODateWithMs), wanted.toString(Qt::ISODateWithMs)));
    }
    if (column == QStringLiteral("flag"))
        return actual.toBool() == expected.toBool()
            || fail(QStringLiteral("bool mismatch: stored %1, expected %2")
                        .arg(actual.toBool()).arg(expected.toBool()));
    if (column == QStringLiteral("amount"))
        return actual.toLongLong() == expected.toLongLong()
            || fail(QStringLiteral("64-bit mismatch: stored %1, expected %2")
                        .arg(actual.toLongLong()).arg(expected.toLongLong()));
    return fail(QStringLiteral("unknown column %1").arg(column));
}

struct SeedRow
{
    const char* k;
    QString label;   // a null QString seeds SQL NULL
    qlonglong amount;
    bool flag;
};

// Engine-appropriate SQL text literal: T-SQL needs the N'' prefix for
// Unicode and PostgreSQL spells its booleans differently.
QString textLiteral(const QString& engine, const QString& value)
{
    if (value.isNull())
        return QStringLiteral("NULL");
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    return (engine == QStringLiteral("sqlserver") ? QStringLiteral("N'%1'")
                                                  : QStringLiteral("'%1'"))
        .arg(escaped);
}

QString boolLiteral(const QString& engine, bool value)
{
    if (engine == QStringLiteral("postgresql"))
        return value ? QStringLiteral("true") : QStringLiteral("false");
    return value ? QStringLiteral("1") : QStringLiteral("0");
}

bool seedRows(const QSqlDatabase& db, const QString& table, const QString& engine,
              const QVector<SeedRow>& rows, QString* error)
{
    QStringList tuples;
    for (const SeedRow& row : rows)
    {
        tuples << QStringLiteral("(%1, %2, %3, %4)")
                      .arg(textLiteral(engine, QString::fromLatin1(row.k)),
                           textLiteral(engine, row.label), QString::number(row.amount),
                           boolLiteral(engine, row.flag));
    }

    Query seeder(db);
    if (!seeder.performSQL(QStringLiteral("INSERT INTO %1 (k, label, amount, flag) VALUES %2")
                               .arg(table, tuples.join(QStringLiteral(", "))))
             .isActive())
    {
        if (error) *error = seeder.lastError().text();
        return false;
    }
    return true;
}

QStringList resultKeys(const QVariantList& rows)
{
    QStringList keys;
    for (const QVariant& row : rows)
        keys.append(row.toMap().value(QStringLiteral("k")).toString());
    return keys;
}

bool pgConfigured()
{
    return !qEnvironmentVariable("QSQLBUILDER_TEST_PGHOST").isEmpty()
        && !qEnvironmentVariable("QSQLBUILDER_TEST_PGDB").isEmpty()
        && !qEnvironmentVariable("QSQLBUILDER_TEST_PGUSER").isEmpty();
}

bool mssqlConfigured()
{
    return !qEnvironmentVariable("QSQLBUILDER_TEST_MSSQL_ODBC").isEmpty()
        && !qEnvironmentVariable("QSQLBUILDER_TEST_MSSQL_DB").isEmpty();
}

//--- one disposable database per engine row ---------------------------------
//
// The suite borrows the connection it opened: Query objects hold it alive,
// and the fixture closes and removes it once they are gone. External
// engines are fail-closed: configured settings must point at a dedicated
// qsqlbuilder* database, and any connection or DDL problem fails the row.

class EngineFixture
{
public:
    enum Status { Ready, Unavailable, Broken };

    EngineFixture(const QString& engine, const QString& sqliteDir);
    ~EngineFixture();

    EngineFixture(const EngineFixture&) = delete;
    EngineFixture& operator=(const EngineFixture&) = delete;

    Status status() const { return m_status; }
    const QString& reason() const { return m_reason; }
    const QString& table() const { return m_table; }
    QSqlDatabase connection() const { return m_db; }
    bool supportsReturning() const { return m_returning; }
    const QString& insertSkipReason() const { return m_returningReason; }

private:
    void createTable(const QString& ddl);

    QString m_engine;
    QString m_table;
    QString m_reason;
    QString m_returningReason;
    QString m_connName;
    Status m_status = Unavailable;
    bool m_returning = false;
    QSqlDatabase m_db;
};

EngineFixture::EngineFixture(const QString& engine, const QString& sqliteDir)
    : m_engine(engine)
{
    const QString suffix = QUuid::createUuid().toString(QUuid::Id128).left(16);

    if (engine == QStringLiteral("sqlite"))
    {
        if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        {
            m_reason = QStringLiteral("QSQLITE driver is not available in this Qt build");
            return;
        }

        m_connName = QStringLiteral("qsqlb_reg_sqlite_") + suffix;
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
        m_db.setDatabaseName(sqliteDir + QStringLiteral("/qsqlb_reg_") + suffix
                             + QStringLiteral(".sqlite"));
        if (!m_db.open())
        {
            m_status = Broken;
            m_reason = QStringLiteral("failed to open the disposable SQLite file: %1")
                           .arg(m_db.lastError().text());
            return;
        }

        m_table = QStringLiteral("reg_values");
        createTable(QStringLiteral(
            "CREATE TABLE %1 (id INTEGER PRIMARY KEY AUTOINCREMENT, k TEXT NOT NULL, label TEXT, "
            "payload BLOB, day TEXT, moment TEXT, stamp TEXT, flag INTEGER, amount INTEGER)"));

        {
            QSqlQuery version(m_db);
            if (version.exec(QStringLiteral("SELECT sqlite_version()")) && version.next())
            {
                const QString sqliteVersion = version.value(0).toString();
                m_returning = QVersionNumber::fromString(sqliteVersion) >= QVersionNumber(3, 35);
                m_returningReason = QStringLiteral(
                    "SQLite %1 bundled with this Qt has no INSERT ... RETURNING support, needs >= 3.35 "
                    "(known baseline on Qt 5.15.2, SQLite 3.33)").arg(sqliteVersion);
            }
            else
            {
                m_returningReason = QStringLiteral("the SQLite version could not be queried");
            }
        }
        return;
    }

    if (engine == QStringLiteral("postgresql"))
    {
        const QString host = qEnvironmentVariable("QSQLBUILDER_TEST_PGHOST");
        const QString database = qEnvironmentVariable("QSQLBUILDER_TEST_PGDB");
        const QString user = qEnvironmentVariable("QSQLBUILDER_TEST_PGUSER");
        const QString password = qEnvironmentVariable("QSQLBUILDER_TEST_PGPASSWORD");
        const QString portStr = qEnvironmentVariable("QSQLBUILDER_TEST_PGPORT");

        if (host.isEmpty() || database.isEmpty() || user.isEmpty())
        {
            m_reason = QStringLiteral(
                "PostgreSQL not configured: set QSQLBUILDER_TEST_PGHOST, QSQLBUILDER_TEST_PGDB and "
                "QSQLBUILDER_TEST_PGUSER (optionally QSQLBUILDER_TEST_PGPASSWORD and "
                "QSQLBUILDER_TEST_PGPORT) pointing at a dedicated disposable qsqlbuilder* database");
            return;
        }
        if (!database.startsWith(QStringLiteral("qsqlbuilder"), Qt::CaseInsensitive))
        {
            m_status = Broken;
            m_reason = QStringLiteral("QSQLBUILDER_TEST_PGDB must be a dedicated disposable database "
                                      "named qsqlbuilder* (got '%1')").arg(database);
            return;
        }
        if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL")))
        {
            m_status = Broken;
            m_reason = QStringLiteral("QPSQL driver is not available in this Qt build, but the "
                                      "PostgreSQL target is configured");
            return;
        }

        int port = 0;
        if (!portStr.isEmpty())
        {
            bool portOk = false;
            port = portStr.toInt(&portOk);
            if (!portOk || port <= 0 || port >= 65536)
            {
                m_status = Broken;
                m_reason = QStringLiteral("QSQLBUILDER_TEST_PGPORT must be a valid TCP port number");
                return;
            }
        }

        m_connName = QStringLiteral("qsqlb_reg_pg_") + suffix;
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), m_connName);
        m_db.setHostName(host);
        if (port > 0)
            m_db.setPort(port);
        m_db.setDatabaseName(database);
        m_db.setUserName(user);
        m_db.setPassword(password);
        if (!m_db.open())
        {
            m_status = Broken;
            m_reason = QStringLiteral("connection to the configured PostgreSQL server failed: %1")
                           .arg(m_db.lastError().text());
            return;
        }

        QSqlQuery identity(m_db);
        if (!identity.exec(QStringLiteral("SELECT current_database()")) || !identity.next()
            || identity.value(0).toString() != database)
        {
            m_status = Broken;
            m_reason = QStringLiteral("the library connection reached a database other than the "
                                      "configured '%1'").arg(database);
            return;
        }

        m_table = QStringLiteral("qsqlb_reg_") + suffix;
        createTable(QStringLiteral(
            "CREATE TABLE %1 (id bigserial PRIMARY KEY, k text NOT NULL, label text, payload bytea, "
            "day date, moment time, stamp timestamp, flag boolean, amount bigint)"));
        m_returning = true;
        return;
    }

    if (engine == QStringLiteral("sqlserver"))
    {
        const QString odbc = qEnvironmentVariable("QSQLBUILDER_TEST_MSSQL_ODBC");
        const QString database = qEnvironmentVariable("QSQLBUILDER_TEST_MSSQL_DB");

        if (odbc.isEmpty() || database.isEmpty())
        {
            m_reason = QStringLiteral(
                "SQL Server not configured: set QSQLBUILDER_TEST_MSSQL_ODBC to a full ODBC "
                "connection string and QSQLBUILDER_TEST_MSSQL_DB to the disposable qsqlbuilder* "
                "database it targets");
            return;
        }
        if (!database.startsWith(QStringLiteral("qsqlbuilder"), Qt::CaseInsensitive))
        {
            m_status = Broken;
            m_reason = QStringLiteral("QSQLBUILDER_TEST_MSSQL_DB must be a dedicated disposable "
                                      "database named qsqlbuilder* (got '%1')").arg(database);
            return;
        }
        if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QODBC")))
        {
            m_status = Broken;
            m_reason = QStringLiteral("QODBC driver is not available in this Qt build, but the "
                                      "SQL Server target is configured");
            return;
        }

        m_connName = QStringLiteral("qsqlb_reg_mssql_") + suffix;
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QODBC"), m_connName);
        m_db.setDatabaseName(odbc);
        if (!m_db.open())
        {
            m_status = Broken;
            m_reason = QStringLiteral("connection to the configured SQL Server failed: %1")
                           .arg(m_db.lastError().text());
            return;
        }

        QSqlQuery identity(m_db);
        if (!identity.exec(QStringLiteral("SELECT DB_NAME()")) || !identity.next()
            || identity.value(0).toString() != database)
        {
            m_status = Broken;
            m_reason = QStringLiteral("the QODBC connection reached a database other than the "
                                      "configured '%1'").arg(database);
            return;
        }

        m_table = QStringLiteral("qsqlb_reg_m_") + suffix;
        createTable(QStringLiteral(
            "CREATE TABLE %1 (id bigint IDENTITY(1,1) PRIMARY KEY, k nvarchar(64) NOT NULL, "
            "label nvarchar(4000), payload varbinary(max), day date, moment time, "
            "stamp datetime2, flag bit, amount bigint)"));
        m_returning = false;
        m_returningReason = QStringLiteral(
            "INSERT ... RETURNING is invalid T-SQL: the insert paths need OUTPUT INSERTED "
            "(tracked in issue #13)");
        return;
    }

    m_reason = QStringLiteral("unknown engine row: %1").arg(engine);
}

void EngineFixture::createTable(const QString& ddl)
{
    QSqlQuery create(m_db);
    if (create.exec(ddl.arg(m_table)))
    {
        m_status = Ready;
    }
    else
    {
        m_status = Broken;
        m_reason = QStringLiteral("%1: table creation failed: %2")
                       .arg(m_engine, create.lastError().text());
    }
}

EngineFixture::~EngineFixture()
{
    if (m_connName.isEmpty())
        return;

    if (m_status == Ready)
    {
        QSqlQuery drop(m_db);
        if (!drop.exec(QStringLiteral("DROP TABLE %1").arg(m_table)))
            qWarning() << "regression fixture cleanup failed:" << drop.lastError().text();
    }

    m_db.close();
    m_db = QSqlDatabase();
    QSqlDatabase::removeDatabase(m_connName);
}

} // namespace

enum StatementKind
{
    SelectNestedWhere,
    UpdateWhere,
    MultiRowInsert,
    SelectLimitOffset,
    DeleteCompound
};

class RegressionTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void binding_order_data();
    void binding_order();
    void binding_order_detection();

    void compiled_value_bindings_data();
    void compiled_value_bindings();

    void dialectCompilation();
    void connectedDialectSelection();
    void sqliteRejectsUnknownWriteColumns();
    void unknownDbms();
    void insertResults_data();
    void insertResults();

    void roundtrip_data();
    void roundtrip();

    void multi_row_insert_roundtrip_data();
    void multi_row_insert_roundtrip();

    void update_where_order_roundtrip_data();
    void update_where_order_roundtrip();

    void nested_clause_roundtrip_data();
    void nested_clause_roundtrip();

private:
    void addEngineRows();

    QTemporaryDir m_tempDir;
};

void RegressionTest::initTestCase()
{
    QVERIFY2(m_tempDir.isValid(),
             "failed to create a temporary directory for the disposable SQLite files");
    qInfo() << "SQLite driver available:" << QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"));
    qInfo() << "PostgreSQL target configured:" << pgConfigured();
    qInfo() << "SQL Server target configured:" << mssqlConfigured();
}

void RegressionTest::addEngineRows()
{
    QTest::addColumn<QString>("engine");
    QTest::newRow("sqlite") << QStringLiteral("sqlite");
    QTest::newRow("postgresql") << QStringLiteral("postgresql");
    QTest::newRow("sqlserver") << QStringLiteral("sqlserver");
}

/***************************************************************************************/

void RegressionTest::binding_order_data()
{
    QTest::addColumn<int>("statement");
    QTest::newRow("SELECT nested WHERE") << int(SelectNestedWhere);
    QTest::newRow("UPDATE SET before WHERE") << int(UpdateWhere);
    QTest::newRow("multi-row INSERT") << int(MultiRowInsert);
    QTest::newRow("SELECT WHERE LIMIT OFFSET") << int(SelectLimitOffset);
    QTest::newRow("DELETE compound WHERE") << int(DeleteCompound);
}

void RegressionTest::binding_order()
{
    QFETCH(int, statement);

    QString why;
    switch (statement)
    {
    case SelectNestedWhere:
        QVERIFY2(matchesStatement(buildSelectNestedWhere(), expectedSelectNestedWhere(), &why),
                 qPrintable(why));
        break;
    case UpdateWhere:
        QVERIFY2(matchesStatement(buildUpdateWhere(), expectedUpdateWhere(), &why), qPrintable(why));
        break;
    case MultiRowInsert:
        QVERIFY2(matchesStatement(buildMultiRowInsert(), expectedMultiRowInsert(), &why),
                 qPrintable(why));
        break;
    case SelectLimitOffset:
        QVERIFY2(matchesStatement(buildSelectLimitOffset(), expectedSelectLimitOffset(), &why),
                 qPrintable(why));
        break;
    case DeleteCompound:
        QVERIFY2(matchesStatement(buildDeleteCompound(), expectedDeleteCompound(), &why),
                 qPrintable(why));
        break;
    default:
        QFAIL("unknown statement row");
    }
}

void RegressionTest::binding_order_detection()
{
    // The exact-order checks above mean nothing if the comparison accepts
    // anything: prove it rejects every intentional mistake it must catch.

    const auto insert = buildMultiRowInsert();
    const auto insertExpected = expectedMultiRowInsert();
    QString why;
    QVERIFY(matchesStatement(insert, insertExpected, &why)); // it accepts the correct expectation

    auto crossRow = insertExpected.bindings;
    std::swap(crossRow[1], crossRow[4]);
    QVERIFY2(!matchesStatement(insert, insertExpected.sql, crossRow, &why),
             qPrintable(QStringLiteral("a swap of two bindings across rows was accepted: %1").arg(why)));

    auto reversed = insertExpected.bindings;
    std::reverse(reversed.begin(), reversed.end());
    QVERIFY2(!matchesStatement(insert, insertExpected.sql, reversed, &why),
             qPrintable(QStringLiteral("a fully reversed binding list was accepted: %1").arg(why)));

    auto altered = insertExpected.bindings;
    altered[0] = QStringLiteral("mX");
    QVERIFY2(!matchesStatement(insert, insertExpected.sql, altered, &why),
             qPrintable(QStringLiteral("a changed binding value was accepted: %1").arg(why)));

    auto filled = insertExpected.bindings;
    filled[7] = QStringLiteral("value");
    QVERIFY2(!matchesStatement(insert, insertExpected.sql, filled, &why),
             "a value where the statement binds a NULL was accepted");

    QVERIFY(matchesStatement(OP::EQ("v", QVariant::fromValue(qlonglong{7})).build(),
                             QStringLiteral("\"v\" = ?"), {QVariant::fromValue(qlonglong{7})}, &why));
    QVERIFY2(!matchesStatement(OP::EQ("v", QVariant::fromValue(qlonglong{7})).build(),
                                QStringLiteral("\"v\" = ?"), {QVariant(7)}, &why),
             qPrintable(QStringLiteral("an int where the statement binds a 64-bit value was accepted: %1")
                            .arg(why)));

    const auto update = buildUpdateWhere();
    const auto updateExpected = expectedUpdateWhere();
    QVERIFY(matchesStatement(update, updateExpected, &why));
    auto setWhereSwapped = updateExpected.bindings;
    std::swap(setWhereSwapped[0], setWhereSwapped[3]); // first SET value against first WHERE value
    QVERIFY2(!matchesStatement(update, updateExpected.sql, setWhereSwapped, &why),
             qPrintable(QStringLiteral("a SET/WHERE binding swap was accepted: %1").arg(why)));

    auto wrongSql = insertExpected.sql;
    wrongSql.replace(QStringLiteral("RETURNING id;"), QStringLiteral("RETURNING idx;"));
    QVERIFY2(!matchesStatement(insert, wrongSql, insertExpected.bindings, &why),
             qPrintable(QStringLiteral("a different SQL text was accepted: %1").arg(why)));
}

/***************************************************************************************/

void RegressionTest::compiled_value_bindings_data()
{
    QTest::addColumn<QVariant>("value");
    for (const ValueCase& testCase : valueCases())
        QTest::newRow(testCase.name) << testCase.value;
}

void RegressionTest::compiled_value_bindings()
{
    QFETCH(QVariant, value);

    // every data value stays one bound parameter with its original type;
    // the SQL text is the same fixed template whatever the value is, so a
    // value that leaked into the SQL cannot pass this comparison
    QString why;
    QVERIFY2(matchesStatement(OP::EQ("v", value).build(), QStringLiteral("\"v\" = ?"), {value}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Inserter("reg", {"v"}, "id").values({value}).build(),
                              QStringLiteral("INSERT INTO reg (v) VALUES (?) RETURNING id;"), {value},
                              &why),
             qPrintable(why));
}

/***************************************************************************************/

void RegressionTest::dialectCompilation()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    const QVariant amount = QVariant::fromValue(qlonglong{5000000000});
    const QVariant null = nullString();
    QString why;

    const auto select = Selector("reg", {"id"}).where(OP::EQ("amount", amount)).offset(2);
    QVERIFY2(matchesStatement(select.build(), QStringLiteral(
        "SELECT \"reg\".\"id\" FROM \"reg\" WHERE \"amount\" = ? OFFSET ?;"), {amount, 2}, &why),
        qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"reg\".\"id\" FROM \"reg\" WHERE `amount` = ? LIMIT -1 OFFSET ?;"), {amount, 2}, &why),
        qPrintable(why));
    QVERIFY(std::holds_alternative<CompileError>(select.build(Dialect::SqlServer)));
    const auto table = TableRef("reg").as("r");
    const auto column = table["a]b"];
    QVERIFY2(matchesStatement(Selector(table, {column}).where(column == amount).build(Dialect::SqlServer),
        QStringLiteral("SELECT [r].[a]]b] FROM [reg] AS [r] WHERE [r].[a]]b] = ?;"), {amount}, &why),
        qPrintable(why));

    const auto insert = Inserter("reg", {"amount", "label"}).values({amount, null}).values({amount, "a"});
    const auto plainSql = QStringLiteral("INSERT INTO reg (amount, label) VALUES (?, ?), (?, ?);");
    const QVariantList insertBindings{amount, null, amount, "a"};
    QVERIFY2(matchesStatement(insert.build(), plainSql, insertBindings, &why), qPrintable(why));
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
        QVERIFY2(matchesStatement(insert.build(dialect), plainSql, insertBindings, &why), qPrintable(why));
    const auto returning = Inserter("reg", {"label"}).values({null}).returning({"a\"b", "id"});
    QVERIFY2(matchesStatement(returning.build(), QStringLiteral(
        "INSERT INTO reg (label) VALUES (?) RETURNING \"a\"\"b\", \"id\";"), {null}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(returning.build(Dialect::SQLite), QStringLiteral(
        "INSERT INTO reg (label) VALUES (?) RETURNING `a\"b`, `id`;"), {null}, &why), qPrintable(why));
    QVERIFY(std::holds_alternative<CompileError>(returning.build(Dialect::SqlServer)));
    QVERIFY(std::holds_alternative<CompileError>(Inserter("reg", {"label"}).values({null}).returning({}).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Inserter("reg", {"label"}).values({null}).returning({"label", "label"}).build()));

    const ColumnRef writeColumn("a]b");
    const auto update = Updater("reg", {{"a]b", null}}).where(writeColumn == amount);
    const auto remove = Deleter("reg", (writeColumn == ColumnRef("guard")) && !OP::EQ("label", amount));
    const auto updateSql = QStringLiteral("UPDATE reg SET \"a]b\" = ? WHERE \"a]b\" = ?;");
    const auto deleteSql = QStringLiteral("DELETE FROM reg WHERE (\"a]b\" = \"guard\") AND (NOT (\"label\" = ?));");
    QVERIFY2(matchesStatement(update.build(), updateSql, {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(), deleteSql, {amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::PostgreSQL), updateSql, {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::PostgreSQL), deleteSql, {amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::SQLite), QStringLiteral(
        "UPDATE reg SET \"a]b\" = ? WHERE `a]b` = ?;"), {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::SQLite), QStringLiteral(
        "DELETE FROM reg WHERE (`a]b` = `guard`) AND (NOT (`label` = ?));"), {amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::SqlServer), QStringLiteral(
        "UPDATE reg SET [a]]b] = ? WHERE [a]]b] = ?;"), {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::SqlServer), QStringLiteral(
        "DELETE FROM reg WHERE ([a]]b] = [guard]) AND (NOT ([label] = ?));"), {amount}, &why), qPrintable(why));
    const auto raw = Deleter("reg", OP::Clause::trustedSql(QStringLiteral("\"id\" > 0"))).build(Dialect::SQLite);
    QVERIFY2(matchesStatement(raw, QStringLiteral("DELETE FROM reg WHERE \"id\" > 0;"), {}, &why), qPrintable(why));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::connectedDialectSelection()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlite"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));
    const auto db = fixture.connection();
    Query sqlite(db, fixture.table());
    Query server(db, Dialect::SqlServer, fixture.table());
    Query postgres(db, Dialect::PostgreSQL);
    const TableRef table(fixture.table());
    QString why;

    const auto sqliteSql = QStringLiteral("SELECT \"reg_values\".\"id\" FROM \"reg_values\" LIMIT -1 OFFSET ?;");
    QVERIFY2(matchesStatement(sqlite.select({"id"}).offset(1).build(), sqliteSql, {1}, &why), qPrintable(why));
    QVERIFY(sqlite.select({"id"}).offset(1).perform().isEmpty());
    QVERIFY2(!sqlite.hasError(), qPrintable(sqlite.lastError().text()));
    QVERIFY2(matchesStatement(postgres.select(table, {table["id"]}).offset(1).build(), QStringLiteral(
        "SELECT \"reg_values\".\"id\" FROM \"reg_values\" OFFSET ?;"), {1}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(server.select({"id"}).build(), QStringLiteral(
        "SELECT [reg_values].[id] FROM [reg_values];"), {}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(server.update({{"k", "changed"}}).where(OP::EQ("id", 1)).build(), QStringLiteral(
        "UPDATE reg_values SET [k] = ? WHERE [id] = ?;"), {"changed", 1}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(server.delete_(OP::EQ("id", 1)).build(), QStringLiteral(
        "DELETE FROM reg_values WHERE [id] = ?;"), {1}, &why), qPrintable(why));

    const auto refused = server.insert({"k"}).values({"unwritten"}).returning({"id"}).execute();
    QCOMPARE(refused.status, ExecutionResult::Status::CompileError);
    QVERIFY(refused.error.databaseText().contains(QStringLiteral("SQL Server")));
    QVERIFY(sqlite.select({"id"}).perform().isEmpty());
    QVERIFY2(!sqlite.hasError(), qPrintable(sqlite.lastError().text()));
}

void RegressionTest::sqliteRejectsUnknownWriteColumns()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlite"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    Query query(fixture.connection(), fixture.table());
    const auto inserted = query.insert({"id", "k", "label"})
        .values({1, "first", "alpha"}).values({2, "second", "beta"}).execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));

    const auto updated = query.update({{"label", "changed"}})
        .where(OP::EQ("id", 1) || OP::NEQ("misspelled", "alpha")).execute();
    QCOMPARE(updated.status, ExecutionResult::Status::PrepareError);
    QVERIFY2(updated.error.databaseText().contains(QStringLiteral("misspelled")), qPrintable(updated.error.text()));

    const auto deleted = query.delete_(OP::EQ("misspelled", "misspelled")).execute();
    QCOMPARE(deleted.status, ExecutionResult::Status::PrepareError);
    QVERIFY2(deleted.error.databaseText().contains(QStringLiteral("misspelled")), qPrintable(deleted.error.text()));

    const auto rows = query.select({"id", "k", "label"}).orderBy("id", Order::ASC).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0).toMap(), (QVariantMap{{"id", 1}, {"k", "first"}, {"label", "alpha"}}));
    QCOMPARE(rows.at(1).toMap(), (QVariantMap{{"id", 2}, {"k", "second"}, {"label", "beta"}}));
}

void RegressionTest::unknownDbms()
{
    using namespace QSqlBuilder;
    const auto name = QStringLiteral("issue12_unknown_dbms");
    {
        auto db = QSqlDatabase::addDatabase(new UnknownDbmsDriver, name);
        QVERIFY(db.open());
        QString message;
        try
        {
            Query inferred(db);
        }
        catch (const std::invalid_argument& error)
        {
            message = QString::fromUtf8(error.what());
        }
        QVERIFY(message.contains(QStringLiteral("unknown DBMS")));
        QVERIFY(message.contains(QStringLiteral("explicit Dialect")));
        QVERIFY(db.isOpen());
        Query explicitDialect(db, Dialect::SqlServer, "reg");
        QString why;
        QVERIFY2(matchesStatement(explicitDialect.select({"id"}).build(), QStringLiteral(
            "SELECT [reg].[id] FROM [reg];"), {}, &why), qPrintable(why));
    }
    QSqlDatabase::removeDatabase(name);
}

void RegressionTest::insertResults_data()
{
    QTest::addColumn<QString>("engine");
    QTest::newRow("sqlite") << QStringLiteral("sqlite");
    QTest::newRow("postgresql") << QStringLiteral("postgresql");
}

void RegressionTest::insertResults()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));
    const auto db = fixture.connection();
    Query keyed(db, fixture.table(), "bogus_legacy_expression");
    const auto withKey = keyed.insert({"k"}).values({"keyed"}).execute();
    QVERIFY2(withKey.succeeded(), qPrintable(withKey.error.text()));
    QCOMPARE(withKey.rowsAffected, 1);
    QVERIFY(withKey.rows.isEmpty());

    Query noKey(db, "issue12_nokey");
    const auto codeType = engine == QStringLiteral("postgresql") ? QStringLiteral("uuid") : QStringLiteral("TEXT");
    QVERIFY2(noKey.performSQL(QStringLiteral(
        "CREATE TEMP TABLE issue12_nokey (label TEXT NOT NULL, "
        "code %1 DEFAULT '10101010-2020-3030-4040-505050505050', "
        "amount BIGINT DEFAULT 5000000000, note TEXT)").arg(codeType)).isActive(),
        qPrintable(noKey.lastError().text()));

    const auto plain = noKey.insert({"label"}).values({"plain"}).execute();
    QVERIFY2(plain.succeeded(), qPrintable(plain.error.text()));
    QCOMPARE(plain.rowsAffected, 1);
    QVERIFY(plain.rows.isEmpty());

    const auto bulk = noKey.insert({"label"}).values({"one"}).values({"two"}).execute();
    QVERIFY2(bulk.succeeded(), qPrintable(bulk.error.text()));
    QCOMPARE(bulk.rowsAffected, 2);
    QVERIFY(bulk.rows.isEmpty());
    QVERIFY(!bulk.generatedId);

    auto returning = noKey.insert({"label"}).values({"returned"}).returning({"code", "amount", "note"});
    if (!fixture.supportsReturning())
    {
        QVERIFY(std::holds_alternative<CompileError>(returning.build()));
        const auto refused = std::move(returning).execute();
        QCOMPARE(refused.status, ExecutionResult::Status::CompileError);
        QVERIFY(refused.error.databaseText().contains(QStringLiteral("SQLite 3.35")));
    }
    else
    {
        const auto single = std::move(returning).execute();
        QVERIFY2(single.succeeded(), qPrintable(single.error.text()));
        QCOMPARE(single.rowsAffected, 1);
        QCOMPARE(single.rows.size(), 1);
        const auto row = single.rows.constFirst();
        auto native = noKey.performSQL(QStringLiteral("SELECT code, amount, note FROM issue12_nokey"));
        QVERIFY2(native.next(), qPrintable(noKey.lastError().text()));
        QCOMPARE(row.value("code"), native.value(0));
        QCOMPARE(row.value("code").userType(), native.value(0).userType());
        QVERIFY(!row.value("code").isNull());
        QCOMPARE(row.value("amount").toLongLong(), qlonglong{5000000000});
        QCOMPARE(row.value("amount").userType(), native.value(1).userType());
        QVERIFY(row.contains("note"));
        QVERIFY(row.value("note").isNull());
        native.finish();

        const auto multiple = noKey.insert({"label"}).values({"three"}).values({"four"})
            .returning({"label", "code"}).execute();
        QVERIFY2(multiple.succeeded(), qPrintable(multiple.error.text()));
        QCOMPARE(multiple.rowsAffected, 2);
        QCOMPARE(multiple.rows.size(), 2);
        QVERIFY(!multiple.generatedId);
        QSet<QString> labels;
        for (const auto& returned : multiple.rows)
        {
            labels.insert(returned.value("label").toString());
            QCOMPARE(returned.value("code"), row.value("code"));
        }
        QCOMPARE(labels, (QSet<QString>{"three", "four"}));
        QVERIFY(!noKey.insert({"label"}).values({"typo"}).returning({"missing_column"}).execute());
    }

    QSqlError failure;
    const auto tx = noKey.withTransaction([&] {
        QVERIFY(noKey.insert({"label"}).values({"rolled back"}).execute());
        const auto refused = noKey.insert({"label"}).values({nullString()}).execute();
        QVERIFY(!refused);
        failure = refused.error;
        const auto skipped = noKey.insert({"label"}).values({"skipped"}).execute();
        QCOMPARE(skipped.status, ExecutionResult::Status::TransactionFailed);
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(tx.error, failure);

    const auto stored = noKey.select({"label"}).perform();
    QVERIFY2(!noKey.hasError(), qPrintable(noKey.lastError().text()));
    QCOMPARE(stored.size(), fixture.supportsReturning() ? 6 : 3);

    Query textKey(db, "issue12_keys");
    const auto withoutRowId = engine == QStringLiteral("sqlite") ? QStringLiteral(" WITHOUT ROWID") : QString();
    QVERIFY2(textKey.performSQL(QStringLiteral(
        "CREATE TEMP TABLE issue12_keys (code %1 PRIMARY KEY, \"label`text\" TEXT)%2")
        .arg(codeType, withoutRowId)).isActive(), qPrintable(textKey.lastError().text()));
    const auto code = QStringLiteral("11111111-2222-3333-4444-555555555555");
    const auto inserted = textKey.insert({"code"}).values({code}).execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));
    QVERIFY(!inserted.generatedId);
    if (fixture.supportsReturning())
    {
        const auto secondCode = QStringLiteral("22222222-2222-3333-4444-555555555555");
        const auto key = textKey.insert({"code"}).values({secondCode})
                                .returning({"code", "label`text"}).execute();
        QVERIFY2(key.succeeded(), qPrintable(key.error.text()));
        QCOMPARE(key.rows.size(), 1);
        QCOMPARE(QUuid(key.rows.constFirst().value("code").toString()), QUuid(secondCode));
        QVERIFY(key.rows.constFirst().contains("label`text"));
        QVERIFY(key.rows.constFirst().value("label`text").isNull());
    }
}

void RegressionTest::roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::roundtrip()
{
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));
    if (!fixture.supportsReturning())
        QSKIP(qPrintable(fixture.insertSkipReason()));

    QSqlDatabase db = fixture.connection();
    Query query(db, fixture.table(), QStringLiteral("id"));

    for (const ValueCase& testCase : valueCases())
    {
        const QString name = QString::fromLatin1(testCase.name);
        const QString column = QString::fromLatin1(testCase.column);
        const QString tag = QStringLiteral("[%1/%2] ").arg(engine, name);
        QString why;

        // INSERT
        const QList<int> inserted =
            query.insert({"k", column}).values({name, testCase.value}).perform();
        QVERIFY2(inserted.size() == 1, qPrintable(tag + query.lastError().text()));

        // SELECT the stored value back
        const QVariantList stored =
            query.select({column}).where(OP::EQ("k", name)).perform();
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(stored.size(), 1);
        QVERIFY2(roundTripValueEquals(column, testCase.value,
                                      stored.first().toMap().value(column), &why),
                 qPrintable(tag + why));

        // WHERE with the case value itself selects the row back: typed
        // comparison without trimming or escaping on the way
        QVariantList byValue;
        if (testCase.value.isNull())
            byValue = query.select({"k"}).where(OP::IS_NULL(column)).perform();
        else
            byValue = query.select({"k"}).where(OP::EQ(column, testCase.value)).perform();
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(byValue.size(), 1);
        QCOMPARE(byValue.first().toMap().value(QStringLiteral("k")).toString(), name);

        // UPDATE to the second value, read it back and find it by value
        const auto updated = query.update({{column, testCase.second}})
                                 .where(OP::EQ("k", name))
                                 .execute();
        QVERIFY2(updated.succeeded(), qPrintable(tag + updated.error.text()));
        QCOMPARE(updated.rowsAffected, 1);

        const QVariantList after =
            query.select({column}).where(OP::EQ("k", name)).perform();
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(after.size(), 1);
        QVERIFY2(roundTripValueEquals(column, testCase.second,
                                      after.first().toMap().value(column), &why),
                 qPrintable(tag + why));

        QVariantList bySecond;
        if (testCase.second.isNull())
            bySecond = query.select({"k"}).where(OP::IS_NULL(column)).perform();
        else
            bySecond = query.select({"k"}).where(OP::EQ(column, testCase.second)).perform();
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(bySecond.size(), 1);
        QCOMPARE(bySecond.first().toMap().value(QStringLiteral("k")).toString(), name);

        // DELETE
        const auto removed = query.delete_(OP::EQ("k", name)).execute();
        QVERIFY2(removed.succeeded(), qPrintable(tag + removed.error.text()));
        QCOMPARE(removed.rowsAffected, 1);
        const QVariantList leftover = query.select({"k"}).where(OP::EQ("k", name)).perform();
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(leftover.size(), 0);
    }
}

/***************************************************************************************/

void RegressionTest::multi_row_insert_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::multi_row_insert_roundtrip()
{
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));
    if (!fixture.supportsReturning())
        QSKIP(qPrintable(fixture.insertSkipReason()));

    QSqlDatabase db = fixture.connection();
    Query query(db, fixture.table(), QStringLiteral("id"));

    const QVector<QVariantList> rows{
        {QStringLiteral("m1"), QStringLiteral("O'Brien \"q\" \u0416"),
         QVariant::fromValue(qlonglong{5000000000}), true},
        {QStringLiteral("m2"), QStringLiteral("r.id ?"), QVariant::fromValue(qlonglong{-1}), false},
        {QStringLiteral("m3"), QStringLiteral("  padded \n\t"),
         QVariant::fromValue(std::numeric_limits<qlonglong>::min()), true},
    };

    auto insert = query.insert({"k", "label", "amount", "flag"});
    const QList<int> ids = std::move(insert)
                               .values(rows.at(0))
                               .values(rows.at(1))
                               .values(rows.at(2))
                               .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(ids.size(), 3);

    // each value must land in its own column of its own row, in row order
    const QVariantList stored = query.select({"k", "label", "amount", "flag"})
                                     .orderBy(QStringLiteral("k"), Order::ASC)
                                     .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(stored.size(), 3);
    for (int i = 0; i < rows.size(); ++i)
    {
        const QVariantMap row = stored.at(i).toMap();
        QCOMPARE(row.value(QStringLiteral("k")).toString(), rows.at(i).at(0).toString());
        QCOMPARE(row.value(QStringLiteral("label")).toString(), rows.at(i).at(1).toString());
        QCOMPARE(row.value(QStringLiteral("amount")).toLongLong(), rows.at(i).at(2).toLongLong());
        QCOMPARE(row.value(QStringLiteral("flag")).toBool(), rows.at(i).at(3).toBool());
    }

    // a value from the middle row in WHERE selects exactly that row
    QCOMPARE(resultKeys(query.select({"k"})
                            .where(OP::EQ(QStringLiteral("label"), QStringLiteral("r.id ?")))
                            .perform()),
             QStringList{QStringLiteral("m2")});
}

/***************************************************************************************/

void RegressionTest::update_where_order_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::update_where_order_roundtrip()
{
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    QString seedError;
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"uA", QStringLiteral("seedA"), 10, true},
                       {"uB", QStringLiteral("seedB"), 20, true},
                       {"uC", QStringLiteral("seedC"), 30, true}},
                      &seedError),
             qPrintable(seedError));

    Query query(db, fixture.table(), QStringLiteral("id"));
    const QString updatedLabel = QStringLiteral("  \u03A9'updated' \"x\"  ");

    // SET binding before WHERE binding: a swap would match no row and
    // leave the old value in place
    const auto updated = query.update({{QStringLiteral("label"), updatedLabel}})
                             .where(OP::EQ(QStringLiteral("label"), QStringLiteral("seedB")))
                             .execute();
    QVERIFY2(updated.succeeded(), qPrintable(updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);
    const QVariantList relabeled = query.select({"k"})
                                       .where(OP::EQ(QStringLiteral("label"), updatedLabel))
                                       .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(relabeled), QStringList{QStringLiteral("uB")});
    const QVariantList stale = query.select({"k"})
                                   .where(OP::EQ(QStringLiteral("label"), QStringLiteral("seedB")))
                                   .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(stale), QStringList{});

    // compound WHERE with IN: two rows change, the third stays
    const auto widened = query.update({{QStringLiteral("amount"), 99}})
                             .where(OP::IN(QStringLiteral("k"),
                                           QVariantList{QStringLiteral("uA"), QStringLiteral("uC")}))
                             .execute();
    QVERIFY2(widened.succeeded(), qPrintable(widened.error.text()));
    QCOMPARE(widened.rowsAffected, 2);
    const QVariantList amountA = query.select({"amount"})
                                     .where(OP::EQ(QStringLiteral("k"), QStringLiteral("uA")))
                                     .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(amountA.size(), 1);
    QCOMPARE(amountA.first().toMap().value(QStringLiteral("amount")).toLongLong(), qlonglong{99});
    const QVariantList amountB = query.select({"amount"})
                                     .where(OP::EQ(QStringLiteral("k"), QStringLiteral("uB")))
                                     .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(amountB.size(), 1);
    QCOMPARE(amountB.first().toMap().value(QStringLiteral("amount")).toLongLong(), qlonglong{20});

    // UPDATE to a typed NULL, then IS NULL finds it
    const auto nulled = query.update({{QStringLiteral("label"), nullString()}})
                             .where(OP::EQ(QStringLiteral("k"), QStringLiteral("uA")))
                             .execute();
    QVERIFY2(nulled.succeeded(), qPrintable(nulled.error.text()));
    QCOMPARE(nulled.rowsAffected, 1);
    QCOMPARE(resultKeys(query.select({"k"})
                            .where(OP::IS_NULL(QStringLiteral("label")))
                            .perform()),
             QStringList{QStringLiteral("uA")});

    // DELETE
    const auto removed = query.delete_(OP::EQ(QStringLiteral("k"), QStringLiteral("uC"))).execute();
    QVERIFY2(removed.succeeded(), qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    QCOMPARE(resultKeys(query.select({"k"}).orderBy(QStringLiteral("k"), Order::ASC).perform()),
             (QStringList{QStringLiteral("uA"), QStringLiteral("uB")}));
}

/***************************************************************************************/

void RegressionTest::nested_clause_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::nested_clause_roundtrip()
{
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    const QString omega = QStringLiteral("\u03A9mega");
    const qlonglong big = 9000000000;

    QSqlDatabase db = fixture.connection();
    QString seedError;
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"n1", omega, 1, true},
                       {"n2", QStringLiteral("alpha"), 9000000001, true},
                       {"n3", omega, 1, false},
                       {"n4", QStringLiteral("alpha"), 9000000001, false},
                       {"n5", QStringLiteral("alpha"), 1, true},
                       {"n6", QString(), 5, true}},
                      &seedError),
             qPrintable(seedError));

    Query query(db, fixture.table(), QStringLiteral("id"));
    const auto grouping = [&omega, big] {
        return (OP::EQ(QStringLiteral("label"), omega)
                || OP::GT(QStringLiteral("amount"), QVariant::fromValue(big)))
            && OP::EQ(QStringLiteral("flag"), true);
    };

    // the grouping decides which rows match: with the flag conjunct bound
    // into only one branch, n3 and n4 would appear as well
    QCOMPARE(resultKeys(query.select({"k"})
                            .where(grouping())
                            .orderBy(QStringLiteral("k"), Order::ASC)
                            .perform()),
             (QStringList{QStringLiteral("n1"), QStringLiteral("n2")}));

    // NOT over a compound clause
    QCOMPARE(resultKeys(query.select({"k"})
                            .where(!(OP::EQ(QStringLiteral("label"), omega)
                                     || OP::GT(QStringLiteral("amount"), QVariant::fromValue(big))))
                            .orderBy(QStringLiteral("k"), Order::ASC)
                            .perform()),
             QStringList{QStringLiteral("n5")});

    // IN inside an AND
    QCOMPARE(resultKeys(query.select({"k"})
                            .where(OP::EQ(QStringLiteral("flag"), true)
                                   && OP::IN(QStringLiteral("label"),
                                             QVariantList{QStringLiteral("alpha")}))
                            .orderBy(QStringLiteral("k"), Order::ASC)
                            .perform()),
             (QStringList{QStringLiteral("n2"), QStringLiteral("n5")}));

    // empty IN is deterministically false, not a broken query
    const QVariantList emptyIn = query.select({"k"})
                                     .where(OP::IN(QStringLiteral("label"), QVariantList{})
                                            && OP::EQ(QStringLiteral("flag"), true))
                                     .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(emptyIn), QStringList{});

    // SQL three-valued semantics: a comparison bound to NULL never
    // matches, not even a stored NULL
    const QVariantList nullCompared = query.select({"k"})
                                          .where(OP::EQ(QStringLiteral("label"), nullString()))
                                          .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(nullCompared), QStringList{});

    // IS NULL finds the stored NULL
    QCOMPARE(resultKeys(query.select({"k"})
                            .where(OP::IS_NULL(QStringLiteral("label")))
                            .perform()),
             QStringList{QStringLiteral("n6")});

    // DELETE with the same nested clause, then only the unmatched rows stay
    const auto removed = query.delete_(grouping()).execute();
    QVERIFY2(removed.succeeded(), qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 2);
    QCOMPARE(resultKeys(query.select({"k"}).orderBy(QStringLiteral("k"), Order::ASC).perform()),
             (QStringList{QStringLiteral("n3"), QStringLiteral("n4"), QStringLiteral("n5"),
                          QStringLiteral("n6")}));
}

QTEST_GUILESS_MAIN(RegressionTest)
#include "tst_regression.moc"
