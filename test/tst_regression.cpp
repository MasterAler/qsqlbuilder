#include <QtTest>

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaType>
#include <QSqlDatabase>
#include <QSqlDriver>
#include <QSqlError>
#include <QSqlField>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTime>
#include <QUuid>
#include <QVariant>
#include <QVersionNumber>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include <QSqlBuilder/Column.h>
#include <QSqlBuilder/CompiledQuery.h>
#include <QSqlBuilder/Deleter.h>
#include <QSqlBuilder/Inserter.h>
#include <QSqlBuilder/Query.h>
#include <QSqlBuilder/Selector.h>
#include <QSqlBuilder/Updater.h>
#include <QSqlBuilder/Where.h>

using namespace QSqlBuilder;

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
 * 4. SQL Server (issue #13) without a database: the exact T-SQL it gets
 *    (brackets, OFFSET/FETCH, OUTPUT INSERTED) and what is refused before
 *    the driver (pagination without ORDER BY, the server's parameter and
 *    row budgets); then on a configured server the smoke tests: JOINs,
 *    pagination, transaction rollback, the limits and binary issue #1.
 * 5. The typed writes (issue #33): the exact SQL of UPDATE set() and DELETE
 *    over a declared table per dialect, and on every engine the round-trip
 *    with a typed NULL and what a refused write leaves behind.
 * 6. The typed insert (issue #41): the exact SQL per dialect, fields quoted and
 *    row-major bindings, and on every engine single and bulk inserts with and
 *    without returned columns, typed NULLs, and what a refused build leaves.
 * 7. Raw SQL with bound values (issue #37): a parameterized CTE with bound blobs
 *    and typed NULLs on every engine, a failed statement inside a transaction,
 *    and serialized JSON as one bound text through QPSQL.
 * 8. The everyday predicates (issue #45): LIKE, BETWEEN, NOT IN and IS NOT NULL,
 *    exact SQL and binding order per dialect, and on every engine the patterns,
 *    the bounds, the empty lists and the NULL rules against stored rows.
 * 9. Grouping, ordering and DISTINCT (issue #46): exact SQL and binding order per
 *    dialect, and on every engine sorts with tied keys, groups and distinct rows.
 * 10. The aggregates (issue #47): exact SQL and binding order per dialect, the
 *    refusals outside having(), and on every engine the groups with NULLs, the
 *    filters and the orders against stored rows.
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

// The type a QSqlField carries, as a QVariant that holds nothing else
QVariant typeOfField(const QSqlField& field)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(field.metaType());
#else
    return QVariant(field.type());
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
    // SET bindings must precede WHERE bindings, and the SET order is that of the set() calls
    return Updater(QSqlBuilder::TableRef("reg")).set("alpha", QDate(2026, 12, 20)).set("beta", true).set("gamma", QByteArray::fromHex("00ff"))
        .where(OP::GE("k", QStringLiteral("m2")) && OP::NEQ("a", QVariant::fromValue(qlonglong{-1})))
        .build();
}

StatementExpectation expectedUpdateWhere()
{
    return {QStringLiteral("UPDATE \"reg\" SET \"alpha\" = ?, \"beta\" = ?, \"gamma\" = ? "
                           "WHERE (\"k\" >= ?) AND (\"a\" != ?);"),
            QVariantList{QDate(2026, 12, 20), true, QByteArray::fromHex("00ff"),
                         QStringLiteral("m2"), QVariant::fromValue(qlonglong{-1})}};
}

QSqlBuilder::CompilationResult buildMultiRowInsert()
{
    return Inserter("reg", {"k", "label", "amount"})
        .values({QStringLiteral("m1"), QStringLiteral("O'Brien"),
                 QVariant::fromValue(qlonglong{5000000000})})
        .values({QStringLiteral("m2"), QStringLiteral("r.id"), QVariant::fromValue(qlonglong{-1})})
        .values({QStringLiteral("m3"), QString(), 0})
        .returning({"id"})
        .build();
}

StatementExpectation expectedMultiRowInsert()
{
    return {QStringLiteral("INSERT INTO \"reg\" (\"k\", \"label\", \"amount\") VALUES (?, ?, ?), (?, ?, ?), (?, ?, ?) "
                           "RETURNING \"id\";"),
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
    return Deleter(QSqlBuilder::TableRef("reg"))
        .where(OP::EQ("k", QStringLiteral("m1")) || OP::GT("amount", QVariant::fromValue(qlonglong{-2})))
        .build();
}

StatementExpectation expectedDeleteCompound()
{
    return {QStringLiteral("DELETE FROM \"reg\" WHERE (\"k\" = ?) OR (\"amount\" > ?);"),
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
        {"null_stamp_instant", "stamp_instant", nullDateTime(), QDateTime(QDate(2026, 3, 14), QTime(15, 9, 26))},
        {"datetime_instant", "stamp_instant", QDateTime(QDate(2026, 3, 14), QTime(15, 9, 26, 123)),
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

// What the engine says about a stored value. The null flag is read with CASE WHEN, because
// SQL Server takes no "column IS NULL" in a select list. On SQLite, which keeps a BLOB of
// zero length apart from NULL, the storage class and the length are read as well.
struct StoredValue
{
    bool known = false;
    bool isNull = false;
    QString storageClass;    // SQLite's typeof()
    qlonglong length = -1;   // SQLite's length()
};

// The flag as a CASE WHEN column of a select list read it
StoredValue storedFlag(const QSqlQuery& query, int column)
{
    StoredValue value;
    value.known = true;
    value.isNull = query.value(column).toInt() == 1;
    return value;
}

// The one case where the driver's null flag is wrong: Qt 5 on QSQLITE with a stored BLOB of
// zero length. QSQLITE hands that back as a null QByteArray, and Qt 5's QVariant::isNull()
// follows the array; Qt 6 no longer does. Every fact is required: an empty non-null
// QByteArray expected, a BLOB of length 0 that is not NULL stored, a QByteArray returned.
bool emptyBlobReadAsNull(const QVariant& expected, const QVariant& actual, const StoredValue& stored)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    Q_UNUSED(expected)
    Q_UNUSED(actual)
    Q_UNUSED(stored)
    return false;
#else
    return expected.userType() == int(QMetaType::QByteArray) && !expected.isNull()
        && expected.toByteArray().isEmpty()
        && stored.known && !stored.isNull && stored.storageClass == QLatin1String("blob") && stored.length == 0
        && actual.userType() == int(QMetaType::QByteArray) && actual.toByteArray().isEmpty();
#endif
}

// Compare what the driver returned against what was bound, by the meaning
// of the column: engines hand back strings and integers for the same
// stored value, so the compile-level type checks are not repeated here.
// The null flag is the engine's first, then the driver's.
// wholeSecondTimes: the engine stores QTime values with whole seconds only.
// utcWallClock: the engine stores a QDateTime as a UTC instant, so a column
// without a zone comes back with the input's UTC wall clock (PostgreSQL).
bool roundTripValueEquals(const QString& column, const QVariant& expected, const QVariant& actual,
                          const StoredValue& stored, bool wholeSecondTimes, bool utcWallClock, QString* why)
{
    const auto fail = [why](const QString& message) {
        if (why) *why = message;
        return false;
    };

    if (!stored.known)
        return fail(QStringLiteral("the engine did not say what it stored"));
    if (expected.isNull() != stored.isNull)
        return fail(QStringLiteral("null flag mismatch: stored %1, expected %2")
                        .arg(stored.isNull ? QStringLiteral("NULL") : displayOf(actual),
                             expected.isNull() ? QStringLiteral("NULL") : displayOf(expected)));
    if (expected.isNull())
        // a stored SQL NULL is all the engine can give back, and the driver has to say so
        return actual.isNull()
            || fail(QStringLiteral("null flag mismatch: the driver reports %1 for a stored NULL")
                        .arg(displayOf(actual)));
    if (actual.isNull() && !emptyBlobReadAsNull(expected, actual, stored))
        return fail(QStringLiteral("null flag mismatch: the driver reports NULL for a stored value: %1")
                        .arg(displayOf(actual)));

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
    {
        // QODBC binds and fetches QTime with whole seconds (TIME_STRUCT has
        // no fraction). A QODBC that does not know SQL_SS_TIME2, such as the
        // Qt 5.15 one, hands a SQL Server time column back as the raw
        // 12-byte SQL_SS_TIME2 structure instead of a QTime.
        const QTime whole = expected.toTime();
        const QTime wanted = wholeSecondTimes ? QTime(whole.hour(), whole.minute(), whole.second()) : whole;
        QString mismatch = QStringLiteral("time mismatch: stored %1, expected %2")
                               .arg(actual.toTime().toString(Qt::ISODateWithMs), whole.toString(Qt::ISODateWithMs));
        if (actual.userType() == int(QMetaType::QByteArray))
        {
            const QByteArray raw = actual.toByteArray();
            if (raw.size() != 12)
                return fail(QStringLiteral("time column came back as %1 raw bytes").arg(raw.size()));

            const auto unit16 = [&raw](int at) {
                return quint16(uchar(raw.at(at))) | quint16(uchar(raw.at(at + 1)) << 8);
            };
            const quint32 fraction = quint32(uchar(raw.at(8))) | (quint32(uchar(raw.at(9))) << 8)
                | (quint32(uchar(raw.at(10))) << 16) | (quint32(uchar(raw.at(11))) << 24);
            mismatch = QStringLiteral("time mismatch: stored SQL_SS_TIME2 %1:%2:%3.%4, expected %5")
                           .arg(unit16(0)).arg(unit16(2)).arg(unit16(4)).arg(fraction)
                           .arg(whole.toString(Qt::ISODateWithMs));
            return (unit16(0) == wanted.hour() && unit16(2) == wanted.minute()
                    && unit16(4) == wanted.second() && fraction == 0) || fail(mismatch);
        }
        return actual.toTime() == wanted || fail(mismatch);
    }
    if (column == QStringLiteral("stamp"))
    {
        // A column without a zone keeps a wall clock: the input's own, or the
        // UTC one where the engine stores QDateTime values as instants
        const QDateTime stored = actual.toDateTime();
        const QDateTime wanted = utcWallClock ? expected.toDateTime().toUTC() : expected.toDateTime();
        return (stored.date() == wanted.date() && stored.time() == wanted.time())
            || fail(QStringLiteral("datetime mismatch: stored %1, expected the wall clock of %2")
                        .arg(stored.toString(Qt::ISODateWithMs), wanted.toString(Qt::ISODateWithMs)));
    }
    if (column == QStringLiteral("stamp_instant"))
    {
        // A column that keeps the instant: the epoch must survive, to the
        // millisecond, whatever the client's zone
        const QDateTime stored = actual.toDateTime();
        const QDateTime wanted = expected.toDateTime();
        return stored.toMSecsSinceEpoch() == wanted.toMSecsSinceEpoch()
            || fail(QStringLiteral("instant mismatch: stored %1 (%2 ms), expected %3 (%4 ms)")
                        .arg(stored.toString(Qt::ISODateWithMs))
                        .arg(stored.toMSecsSinceEpoch())
                        .arg(wanted.toString(Qt::ISODateWithMs))
                        .arg(wanted.toMSecsSinceEpoch()));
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
    if (!seeder.executeSql(QStringLiteral("INSERT INTO %1 (k, label, amount, flag) VALUES %2")
                               .arg(table, tuples.join(QStringLiteral(", "))))
             .isActive())
    {
        if (error) *error = seeder.lastError().text();
        return false;
    }
    return true;
}

QStringList columnValues(const QList<QVariantMap>& rows, const QString& column)
{
    QStringList values;
    for (const QVariantMap& row : rows)
        values.append(row.value(column).toString());
    return values;
}

QStringList resultKeys(const QList<QVariantMap>& rows)
{
    return columnValues(rows, QStringLiteral("k"));
}

// Bare columns for select(TableRef, projections), the form that also names
// a table the legacy string API rejects, such as a SQL Server #temporary table
QList<QSqlBuilder::Projection> columns(const QStringList& names)
{
    QList<QSqlBuilder::Projection> projections;
    for (const QString& name : names)
        projections.append(QSqlBuilder::ColumnRef(name));
    return projections;
}

// The fixture table declared the way an application declares its tables (Column.h):
// the columns the typed writes use, with the table's name, unique per run, given
// at construction
struct RegValues
{
    explicit RegValues(const QString& table, QString alias = {})
        : table(QSqlBuilder::aliased(table, alias)) {}

    QSqlBuilder::TableRef table;
    QSqlBuilder::Column<qlonglong> id     {table, "id"};
    QSqlBuilder::Column<QString>   k      {table, "k"};
    QSqlBuilder::Column<QString>   label  {table, "label"};
    QSqlBuilder::Column<bool>      flag   {table, "flag"};
    QSqlBuilder::Column<qlonglong> amount {table, "amount"};

    operator QSqlBuilder::TableRef() const { return table; }
};

// A write the build refuses: build() says why, execute() reports the same as a
// compile error, and nothing reaches the driver
template <typename Builder>
bool refusedWrite(Builder&& builder, const QString& expected, QSqlBuilder::ExecutionResult* result)
{
    const auto built = builder.build();
    const auto* error = std::get_if<QSqlBuilder::CompileError>(&built);
    *result = std::move(builder).execute();
    return error && error->message.contains(expected)
        && result->status == QSqlBuilder::ExecutionResult::Status::CompileError
        && result->rowsAffected == -1
        && result->error.type() == QSqlError::StatementError
        && result->error.databaseText().contains(expected);
}

// The same for a typed insert, whose builder is moved into execute()
template <typename Builder>
bool refusedTypedInsert(Builder&& builder, const QString& expected)
{
    const auto built = builder.build();
    const auto* error = std::get_if<QSqlBuilder::CompileError>(&built);
    const auto result = std::move(builder).execute();
    return error && error->message.contains(expected)
        && result.status == QSqlBuilder::ExecutionResult::Status::CompileError
        && result.rowsAffected == -1
        && result.error.databaseText().contains(expected);
}

// A regular table on the fixture connection. Only the instance that created
// it drops it, and a failed drop is reported: a silent leftover or a DROP of
// something that was never created would both hide a problem.
class ScopedTable
{
public:
    ScopedTable(const QSqlDatabase& db, const QString& ddl)
        : m_db(db), m_suffix(QUuid::createUuid().toString(QUuid::Id128).left(16))
        , m_name(QStringLiteral("qsqlb_reg_") + m_suffix), m_ddl(ddl)
    { }

    ~ScopedTable()
    {
        if (!m_created)
            return;

        QSqlQuery drop(m_db);
        if (!drop.exec(QStringLiteral("DROP TABLE %1").arg(m_name)))
            qWarning() << "regression fixture cleanup failed:" << drop.lastError().text();
    }

    ScopedTable(const ScopedTable&) = delete;
    ScopedTable& operator=(const ScopedTable&) = delete;

    bool create(QString* error)
    {
        QSqlQuery create(m_db);
        if (!create.exec(QString(m_ddl).arg(m_name)))
        {
            *error = create.lastError().text();
            return false;
        }
        m_created = true;
        return true;
    }

    const QString& name() const { return m_name; }
    // For the schema-scoped objects that belong to this table, such as a trigger:
    // its name must be as unique as the table's, or concurrent runs on the same
    // disposable database collide
    const QString& suffix() const { return m_suffix; }

private:
    QSqlDatabase m_db;
    QString m_suffix;
    QString m_name;
    QString m_ddl;
    bool m_created = false;
};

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
    // The PostgreSQL session time zone the fixture pinned, empty elsewhere
    const QString& sessionTimeZone() const { return m_sessionTimeZone; }
    // Whether the engine returns columns from an INSERT, which the tests that ask for them need
    bool supportsInsertResults() const { return m_returning; }
    // QODBC cannot tell how many rows an INSERT ... OUTPUT wrote
    bool reportsAffectedRowsWithOutput() const { return m_engine != QStringLiteral("sqlserver"); }
    // false for an ODBC driver without the engine's date and time types, the
    // deprecated "SQL Server" driver shipped with Windows: it reports a date
    // column as text and cannot bind QDate or QTime parameters
    bool bindsDateParameters() const { return m_bindsDateParameters; }

private:
    void createTable(const QString& ddl);

    QString m_engine;
    QString m_table;
    QString m_reason;
    QString m_sessionTimeZone;
    QString m_connName;
    Status m_status = Unavailable;
    bool m_returning = false;
    bool m_bindsDateParameters = true;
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
            "payload BLOB, day TEXT, moment TEXT, stamp TEXT, stamp_instant TEXT, flag INTEGER, amount INTEGER)"));

        {
            // INSERT ... RETURNING needs SQLite 3.35; the Qt 5.15.2 package bundles 3.33
            QSqlQuery version(m_db);
            if (version.exec(QStringLiteral("SELECT sqlite_version()")) && version.next())
                m_returning = QVersionNumber::fromString(version.value(0).toString()) >= QVersionNumber(3, 35);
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
            "day date, moment time, stamp timestamp, stamp_instant timestamptz, flag boolean, amount bigint)"));
        if (m_status != Ready)
            return;

        // QPSQL sends every QDateTime as a UTC instant, and a column without a
        // zone shows that instant in the session time zone. The session zone is
        // pinned to UTC, as QPSQL itself does from Qt 6.8, so the expected wall
        // clock does not depend on the server's default; the client's zone is
        // left alone (issue #39).
        QSqlQuery zone(m_db);
        if (!zone.exec(QStringLiteral("SET TIME ZONE 'UTC'")) || !zone.exec(QStringLiteral("SHOW TimeZone"))
            || !zone.next())
        {
            m_status = Broken;
            m_reason = QStringLiteral("the session time zone could not be pinned to UTC: %1")
                           .arg(zone.lastError().text());
            return;
        }
        m_sessionTimeZone = zone.value(0).toString();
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
            "stamp datetime2, stamp_instant datetime2, flag bit, amount bigint)"));
        if (m_status != Ready)
            return;

        m_returning = true;

        // Which date and time types this ODBC driver knows, read from the
        // metadata of the table just created: nothing is executed, so no error
        // can pass for the answer. The deprecated "SQL Server" driver shipped
        // with Windows has none of them: it reports a date column as text and
        // fails a QDate or QTime binding with S1C00, so the temporal value cases
        // cannot run through it. Any other answer than these two breaks the
        // fixture with the diagnostic instead of skipping them.
        const QVariant dayType = typeOfField(m_db.record(m_table).field(QStringLiteral("day")));
        if (dayType.userType() == int(QMetaType::QString))
        {
            m_bindsDateParameters = false;
        }
        else if (dayType.userType() != int(QMetaType::QDate))
        {
            m_status = Broken;
            m_reason = QStringLiteral("%1: the ODBC driver reports the date column as \"%2\"; expected QDate, "
                                      "or QString from the deprecated SQL Server driver: %3")
                           .arg(m_engine, typeNameOf(dayType), m_db.lastError().text());
        }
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
    void selectLimitCompilation_data();
    void selectLimitCompilation();
    void selectLimitExecution_data();
    void selectLimitExecution();
    void connectedDialectSelection();
    void sqliteRejectsUnknownWriteColumns();
    void unknownDbms();
    void insertResults_data();
    void insertResults();

    // QDateTime through QPSQL (issue #39): wall clock against instant
    void postgresqlTimestampSemantics();

    void roundtrip_data();
    void roundtrip();

    void multi_row_insert_roundtrip_data();
    void multi_row_insert_roundtrip();

    void update_where_order_roundtrip_data();
    void update_where_order_roundtrip();

    void nested_clause_roundtrip_data();
    void nested_clause_roundtrip();

    // The typed writes (issue #33): the exact SQL per dialect without a database,
    // then the round-trip on every configured engine
    void typedWriteCompilation();
    void typed_write_roundtrip_data();
    void typed_write_roundtrip();

    // The typed insert (issue #41): the exact SQL per dialect without a database, then
    // the round-trip on every configured engine
    void typedInsertCompilation();
    void typed_insert_roundtrip_data();
    void typed_insert_roundtrip();

    // The everyday predicates (issue #45): the exact SQL and binding order per dialect
    // without a database, then the round-trip on every configured engine
    void predicateCompilation();
    void predicate_roundtrip_data();
    void predicate_roundtrip();

    // Grouping, ordering and DISTINCT (issue #46): the exact SQL and binding order per
    // dialect without a database, then the round-trip on every configured engine
    void orderGroupCompilation();
    void order_group_distinct_roundtrip_data();
    void order_group_distinct_roundtrip();
    void string_names_roundtrip_data();
    void string_names_roundtrip();

    // The aggregates (issue #47): the exact SQL and binding order per dialect without a
    // database, the refusals outside having(), then the round-trip on every configured engine
    void aggregateCompilation();
    void aggregate_roundtrip_data();
    void aggregate_roundtrip();

    // Raw SQL with bound values (issue #37): the CTE and the bound values on every
    // configured engine, the failed statement in a transaction on every engine too
    void raw_bindings_data();
    void raw_bindings();
    void raw_bindings_transaction_data();
    void raw_bindings_transaction();

    // Serialized JSON as a bound QString through QPSQL (issue #37)
    void postgresqlJsonText();

    // SQL Server (issue #13): the generated T-SQL and its refusals need no
    // database; the smoke tests below run on the configured server only
    void sqlserver_syntax();
    void sqlserver_refusals();
    void sqlserverJoins();
    void sqlserverPagination();
    void sqlserverTransactionRollback();
    void sqlserverInsertLimits();
    void sqlserverOutputRefusals();
    void issue1_binary_file_insert();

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
    wrongSql.replace(QStringLiteral("RETURNING \"id\";"), QStringLiteral("RETURNING \"idx\";"));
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
    QVERIFY2(matchesStatement(Inserter("reg", {"v"}).values({value}).returning({"id"}).build(),
                              QStringLiteral("INSERT INTO \"reg\" (\"v\") VALUES (?) RETURNING \"id\";"), {value},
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
    const auto plainSql = QStringLiteral("INSERT INTO \"reg\" (\"amount\", \"label\") VALUES (?, ?), (?, ?);");
    const QVariantList insertBindings{amount, null, amount, "a"};
    QVERIFY2(matchesStatement(insert.build(), plainSql, insertBindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(insert.build(Dialect::SQLite), plainSql, insertBindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(insert.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [reg] ([amount], [label]) VALUES (?, ?), (?, ?);"), insertBindings, &why), qPrintable(why));
    const auto returning = Inserter("reg", {"label"}).values({null}).returning({"a\"b", "id"});
    QVERIFY2(matchesStatement(returning.build(), QStringLiteral(
        "INSERT INTO \"reg\" (\"label\") VALUES (?) RETURNING \"a\"\"b\", \"id\";"), {null}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(returning.build(Dialect::SQLite), QStringLiteral(
        "INSERT INTO \"reg\" (\"label\") VALUES (?) RETURNING `a\"b`, `id`;"), {null}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(returning.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [reg] ([label]) OUTPUT INSERTED.[a\"b], INSERTED.[id] VALUES (?);"), {null}, &why), qPrintable(why));
    QVERIFY(std::holds_alternative<CompileError>(Inserter("reg", {"label"}).values({null}).returning({}).build()));
    QVERIFY(std::holds_alternative<CompileError>(
        Inserter("reg", {"label"}).values({null}).returning({"label", "label"}).build()));

    const ColumnRef writeColumn("a]b");
    const auto update = Updater(QSqlBuilder::TableRef("reg")).set("a]b", null).where(writeColumn == amount);
    const auto remove = Deleter(QSqlBuilder::TableRef("reg")).where((writeColumn == ColumnRef("guard")) && !OP::EQ("label", amount));
    const auto updateSql = QStringLiteral("UPDATE \"reg\" SET \"a]b\" = ? WHERE \"a]b\" = ?;");
    const auto deleteSql = QStringLiteral("DELETE FROM \"reg\" WHERE (\"a]b\" = \"guard\") AND (NOT (\"label\" = ?));");
    QVERIFY2(matchesStatement(update.build(), updateSql, {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(), deleteSql, {amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::PostgreSQL), updateSql, {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::PostgreSQL), deleteSql, {amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::SQLite), QStringLiteral(
        "UPDATE \"reg\" SET \"a]b\" = ? WHERE `a]b` = ?;"), {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::SQLite), QStringLiteral(
        "DELETE FROM \"reg\" WHERE (`a]b` = `guard`) AND (NOT (`label` = ?));"), {amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::SqlServer), QStringLiteral(
        "UPDATE [reg] SET [a]]b] = ? WHERE [a]]b] = ?;"), {null, amount}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::SqlServer), QStringLiteral(
        "DELETE FROM [reg] WHERE ([a]]b] = [guard]) AND (NOT ([label] = ?));"), {amount}, &why), qPrintable(why));
    const auto raw = Deleter(QSqlBuilder::TableRef("reg")).where(OP::Clause::trustedSql(QStringLiteral("\"id\" > 0")))
                      .build(Dialect::SQLite);
    QVERIFY2(matchesStatement(raw, QStringLiteral("DELETE FROM \"reg\" WHERE \"id\" > 0;"), {}, &why), qPrintable(why));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::selectLimitCompilation_data()
{
    using QSqlBuilder::Dialect;
    QTest::addColumn<int>("dialectValue");
    QTest::addColumn<QString>("select");
    QTest::addColumn<QString>("offsetOnly");
    QTest::newRow("postgresql") << int(Dialect::PostgreSQL) << QStringLiteral(
        "SELECT DISTINCT %1\"reg\".\"id\" FROM \"reg\" WHERE \"amount\" BETWEEN ? AND ? ORDER BY \"reg\".\"id\" DESC")
        << QStringLiteral(" OFFSET ?");
    QTest::newRow("sqlite") << int(Dialect::SQLite) << QStringLiteral(
        "SELECT DISTINCT %1\"reg\".\"id\" FROM \"reg\" WHERE `amount` BETWEEN ? AND ? ORDER BY \"reg\".\"id\" DESC")
        << QStringLiteral(" LIMIT -1 OFFSET ?");
    QTest::newRow("sqlserver") << int(Dialect::SqlServer) << QStringLiteral(
        "SELECT DISTINCT %1[reg].[id] FROM [reg] WHERE [amount] BETWEEN ? AND ? ORDER BY [reg].[id] DESC")
        << QStringLiteral(" OFFSET ? ROWS");
}

void RegressionTest::selectLimitCompilation()
{
    using namespace QSqlBuilder;
    QFETCH(int, dialectValue);
    QFETCH(QString, select);
    QFETCH(QString, offsetOnly);
    const auto dialect = static_cast<Dialect>(dialectValue);
    const bool sqlServer = dialect == Dialect::SqlServer;
    const auto lower = QVariant::fromValue(qlonglong{5000000000});
    const auto makeSelect = [&] {
        return Selector("reg", {"id"}).distinct()
            .where(OP::BETWEEN("amount", lower, 7)).orderBy("id", Order::DESC);
    };
    const auto sql = select.arg(QString());
    QString why;
    QVERIFY2(matchesStatement(makeSelect().build(dialect), sql + ';', {lower, 7}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(makeSelect().offset(3).build(dialect), sql + offsetOnly + ';',
                              {lower, 7, 3}, &why), qPrintable(why));

    const auto zeroSql = sqlServer ? select.arg(QStringLiteral("TOP (0) "))
                                   : sql + QStringLiteral(" LIMIT ?");
    const auto zeroBindings = sqlServer ? QVariantList{lower, 7} : QVariantList{lower, 7, 0};
    QVERIFY2(matchesStatement(makeSelect().limit(0).build(dialect), zeroSql + ';',
                              zeroBindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(makeSelect().limit(4).limit(0).offset(3).build(dialect),
                              zeroSql + (sqlServer ? QString() : QStringLiteral(" OFFSET ?")) + ';',
                              sqlServer ? zeroBindings : QVariantList{lower, 7, 0, 3}, &why), qPrintable(why));

    const auto positive = sqlServer ? sql + QStringLiteral(" OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;")
                                    : sql + QStringLiteral(" LIMIT ? OFFSET ?;");
    QVERIFY2(matchesStatement(makeSelect().limit(-1).limit(4).offset(3).build(dialect), positive,
                              sqlServer ? QVariantList{lower, 7, 3, 4} : QVariantList{lower, 7, 4, 3},
                              &why), qPrintable(why));

    for (const int count : {-1, -7})
    {
        const auto built = makeSelect().limit(4).limit(count).build(dialect);
        const auto* error = std::get_if<CompileError>(&built);
        QVERIFY(error && error->message.contains(QStringLiteral("LIMIT must be non-negative")));
    }

    if (sqlServer)
    {
        const auto unsorted = Selector("reg", {"id"}).limit(0).build(dialect);
        const auto* sortError = std::get_if<CompileError>(&unsorted);
        QVERIFY(sortError && sortError->message.contains(QStringLiteral("orderBy()")));

        const auto negativeOffset = makeSelect().limit(0).offset(-1).build(dialect);
        const auto* offsetError = std::get_if<CompileError>(&negativeOffset);
        QVERIFY(offsetError && offsetError->message.contains(QStringLiteral("negative OFFSET")));
    }
}

void RegressionTest::selectLimitExecution_data()
{
    addEngineRows();
}

void RegressionTest::selectLimitExecution()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    const auto db = fixture.connection();
    QString seedError;
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"a", QStringLiteral("same"), 10, true},
                       {"b", QStringLiteral("same"), 20, true},
                       {"c", QStringLiteral("other"), 30, true}}, &seedError), qPrintable(seedError));
    Query query(db);
    const RegValues t(fixture.table());
    const auto sorted = [&] { return query.select(t, {t.k}).orderBy(t.k, Order::ASC); };

    for (const auto& result : {
             sorted().limit(0).execute(),
             sorted().limit(0).offset(1).execute(),
             query.select(t, {COUNT().as("total")}).orderBy(COUNT(), Order::ASC).limit(0).execute(),
             query.select(t, {t.label}).distinct().orderBy(t.label, Order::ASC).limit(0).execute()})
    {
        QVERIFY2(result.succeeded(), qPrintable(result.error.text()));
        QVERIFY(result.rows.isEmpty());
    }

    const auto invalid = query.select(t, {ColumnRef("missing_column")})
        .orderBy(t.k, Order::ASC).limit(0).execute();
    QVERIFY(invalid.status == SelectResult::Status::PrepareError
            || invalid.status == SelectResult::Status::ExecError);

    auto negative = sorted().limit(-1);
    const auto built = negative.build();
    const auto* error = std::get_if<CompileError>(&built);
    QVERIFY(error && error->message.contains(QStringLiteral("LIMIT must be non-negative")));
    const auto rejected = std::move(negative).execute();
    QCOMPARE(rejected.status, SelectResult::Status::CompileError);
    QCOMPARE(rejected.error.databaseText(), error->message);

    const auto page = sorted().limit(1).offset(1).execute();
    QVERIFY2(page.succeeded(), qPrintable(page.error.text()));
    QCOMPARE(resultKeys(page.rows), QStringList{QStringLiteral("b")});
}

void RegressionTest::connectedDialectSelection()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlite"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));
    const auto db = fixture.connection();
    Query sqlite(db);
    Query server(db, Dialect::SqlServer);
    Query postgres(db, Dialect::PostgreSQL);
    const TableRef table(fixture.table());
    QString why;

    const auto sqliteSql = QStringLiteral("SELECT \"reg_values\".\"id\" FROM \"reg_values\" LIMIT -1 OFFSET ?;");
    QVERIFY2(matchesStatement(sqlite.select(fixture.table(), {"id"}).offset(1).build(), sqliteSql, {1}, &why), qPrintable(why));
    QVERIFY(sqlite.select(fixture.table(), {"id"}).offset(1).execute().rows.isEmpty());
    QVERIFY2(!sqlite.hasError(), qPrintable(sqlite.lastError().text()));
    QVERIFY2(matchesStatement(postgres.select(table, {table["id"]}).offset(1).build(), QStringLiteral(
        "SELECT \"reg_values\".\"id\" FROM \"reg_values\" OFFSET ?;"), {1}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(server.select(fixture.table(), {"id"}).build(), QStringLiteral(
        "SELECT [reg_values].[id] FROM [reg_values];"), {}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(server.update(fixture.table()).set("k", "changed").where(OP::EQ("id", 1)).build(), QStringLiteral(
        "UPDATE [reg_values] SET [k] = ? WHERE [id] = ?;"), {"changed", 1}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(server.deleteFrom(fixture.table()).where(OP::EQ("id", 1)).build(), QStringLiteral(
        "DELETE FROM [reg_values] WHERE [id] = ?;"), {1}, &why), qPrintable(why));

    // SQL Server dialect on this connection: OUTPUT INSERTED for returned columns,
    // and pagination without a sort order refused before anything reaches the driver
    QVERIFY2(matchesStatement(server.insert(fixture.table(), {"k"}).values({"unwritten"}).returning({"id"}).build(), QStringLiteral(
        "INSERT INTO [reg_values] ([k]) OUTPUT INSERTED.[id] VALUES (?);"), {"unwritten"}, &why), qPrintable(why));
    QVERIFY(server.select(fixture.table(), {"id"}).offset(1).execute().rows.isEmpty());
    QVERIFY2(server.lastError().databaseText().contains(QStringLiteral("orderBy()")), qPrintable(server.lastError().text()));
    QVERIFY(sqlite.select(fixture.table(), {"id"}).execute().rows.isEmpty());
    QVERIFY2(!sqlite.hasError(), qPrintable(sqlite.lastError().text()));
}

void RegressionTest::sqliteRejectsUnknownWriteColumns()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlite"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    Query query(fixture.connection());
    const auto inserted = query.insert(fixture.table(), {"id", "k", "label"})
        .values({1, "first", "alpha"}).values({2, "second", "beta"}).execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));

    const auto updated = query.update(fixture.table()).set("label", "changed")
        .where(OP::EQ("id", 1) || OP::NEQ("misspelled", "alpha")).execute();
    QCOMPARE(updated.status, ExecutionResult::Status::PrepareError);
    QVERIFY2(updated.error.databaseText().contains(QStringLiteral("misspelled")), qPrintable(updated.error.text()));

    const auto deleted = query.deleteFrom(fixture.table()).where(OP::EQ("misspelled", "misspelled")).execute();
    QCOMPARE(deleted.status, ExecutionResult::Status::PrepareError);
    QVERIFY2(deleted.error.databaseText().contains(QStringLiteral("misspelled")), qPrintable(deleted.error.text()));

    const auto rows = query.select(fixture.table(), {"id", "k", "label"}).orderBy("id", Order::ASC).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0), (QVariantMap{{"id", 1}, {"k", "first"}, {"label", "alpha"}}));
    QCOMPARE(rows.at(1), (QVariantMap{{"id", 2}, {"k", "second"}, {"label", "beta"}}));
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
        Query explicitDialect(db, Dialect::SqlServer);
        QString why;
        QVERIFY2(matchesStatement(explicitDialect.select("reg", {"id"}).build(), QStringLiteral(
            "SELECT [reg].[id] FROM [reg];"), {}, &why), qPrintable(why));
    }
    QSqlDatabase::removeDatabase(name);
}

void RegressionTest::insertResults_data()
{
    QTest::addColumn<QString>("engine");
    QTest::newRow("sqlite") << QStringLiteral("sqlite");
    QTest::newRow("postgresql") << QStringLiteral("postgresql");
    QTest::newRow("sqlserver") << QStringLiteral("sqlserver");
}

void RegressionTest::insertResults()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);
    const bool sqlServer = engine == QStringLiteral("sqlserver");

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));
    const auto db = fixture.connection();
    Query keyed(db);
    const auto withKey = keyed.insert(fixture.table(), {"k"}).values({"keyed"}).execute();
    QVERIFY2(withKey.succeeded(), qPrintable(withKey.error.text()));
    QCOMPARE(withKey.rowsAffected, 1);
    QVERIFY(withKey.rows.isEmpty());

    // Tables without a key: temporary on every engine, #temporary on SQL Server
    const QString noKeyName = sqlServer ? QStringLiteral("#issue12_nokey") : QStringLiteral("issue12_nokey");
    const QString codeType = engine == QStringLiteral("postgresql") ? QStringLiteral("uuid") : QStringLiteral("TEXT");
    Query noKey(db);
    const QString noKeyDdl = sqlServer
        ? QStringLiteral("CREATE TABLE %1 (label nvarchar(4000) NOT NULL, code uniqueidentifier "
                         "DEFAULT '10101010-2020-3030-4040-505050505050', amount bigint DEFAULT 5000000000, "
                         "note nvarchar(4000))").arg(noKeyName)
        : QStringLiteral("CREATE TEMP TABLE %1 (label TEXT NOT NULL, "
                         "code %2 DEFAULT '10101010-2020-3030-4040-505050505050', "
                         "amount BIGINT DEFAULT 5000000000, note TEXT)").arg(noKeyName, codeType);
    QVERIFY2(noKey.executeSql(noKeyDdl).isActive(), qPrintable(noKey.lastError().text()));

    const auto plain = noKey.insert(noKeyName, {"label"}).values({"plain"}).execute();
    QVERIFY2(plain.succeeded(), qPrintable(plain.error.text()));
    QCOMPARE(plain.rowsAffected, 1);
    QVERIFY(plain.rows.isEmpty());

    const auto bulk = noKey.insert(noKeyName, {"label"}).values({"one"}).values({"two"}).execute();
    QVERIFY2(bulk.succeeded(), qPrintable(bulk.error.text()));
    QCOMPARE(bulk.rowsAffected, 2);
    QVERIFY(bulk.rows.isEmpty());

    auto returning = noKey.insert(noKeyName, {"label"}).values({"returned"}).returning({"code", "amount", "note"});
    if (!fixture.supportsInsertResults())
    {
        QVERIFY(std::holds_alternative<CompileError>(returning.build()));
        const auto refused = std::move(returning).execute();
        QCOMPARE(refused.status, ExecutionResult::Status::CompileError);
        QVERIFY(refused.error.databaseText().contains(QStringLiteral("3.35")));
    }
    else
    {
        const auto single = std::move(returning).execute();
        QVERIFY2(single.succeeded(), qPrintable(single.error.text()));
        // QODBC reports no count for INSERT ... OUTPUT
        QCOMPARE(single.rowsAffected, fixture.reportsAffectedRowsWithOutput() ? 1 : -1);
        QCOMPARE(single.rows.size(), 1);
        const auto row = single.rows.constFirst();
        auto native = noKey.executeSql(QStringLiteral("SELECT code, amount, note FROM %1").arg(noKeyName));
        QVERIFY2(native.next(), qPrintable(noKey.lastError().text()));
        QCOMPARE(row.value("code"), native.value(0));
        QCOMPARE(row.value("code").userType(), native.value(0).userType());
        QVERIFY(!row.value("code").isNull());
        QCOMPARE(row.value("amount").toLongLong(), qlonglong{5000000000});
        QCOMPARE(row.value("amount").userType(), native.value(1).userType());
        QVERIFY(row.contains("note"));
        QVERIFY(row.value("note").isNull());
        native.finish();

        const auto multiple = noKey.insert(noKeyName, {"label"}).values({"three"}).values({"four"})
            .returning({"label", "code"}).execute();
        QVERIFY2(multiple.succeeded(), qPrintable(multiple.error.text()));
        QCOMPARE(multiple.rowsAffected, fixture.reportsAffectedRowsWithOutput() ? 2 : -1);
        QCOMPARE(multiple.rows.size(), 2);
        QSet<QString> labels;
        for (const auto& returned : multiple.rows)
        {
            labels.insert(returned.value("label").toString());
            QCOMPARE(returned.value("code"), row.value("code"));
        }
        QCOMPARE(labels, (QSet<QString>{"three", "four"}));
        QVERIFY(!noKey.insert(noKeyName, {"label"}).values({"typo"}).returning({"missing_column"}).execute());
    }

    QSqlError failure;
    const auto tx = noKey.transact([&] {
        QVERIFY(noKey.insert(noKeyName, {"label"}).values({"rolled back"}).execute());
        const auto refused = noKey.insert(noKeyName, {"label"}).values({nullString()}).execute();
        QVERIFY(!refused);
        failure = refused.error;
        const auto skipped = noKey.insert(noKeyName, {"label"}).values({"skipped"}).execute();
        QCOMPARE(skipped.status, ExecutionResult::Status::TransactionFailed);
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(tx.error, failure);

    const auto stored = noKey.select(TableRef(noKeyName), columns({QStringLiteral("label")})).execute().rows;
    QVERIFY2(!noKey.hasError(), qPrintable(noKey.lastError().text()));
    QCOMPARE(stored.size(), fixture.supportsInsertResults() ? 6 : 3);

    const QString keysName = sqlServer ? QStringLiteral("#issue12_keys") : QStringLiteral("issue12_keys");
    Query textKey(db);
    const QString keysDdl = sqlServer
        ? QStringLiteral("CREATE TABLE %1 (code uniqueidentifier PRIMARY KEY, \"label`text\" nvarchar(4000))")
              .arg(keysName)
        : QStringLiteral("CREATE TEMP TABLE issue12_keys (code %1 PRIMARY KEY, \"label`text\" TEXT)%2")
              .arg(codeType, engine == QStringLiteral("sqlite") ? QStringLiteral(" WITHOUT ROWID") : QString());
    QVERIFY2(textKey.executeSql(keysDdl).isActive(), qPrintable(textKey.lastError().text()));
    const auto code = QStringLiteral("11111111-2222-3333-4444-555555555555");
    const auto inserted = textKey.insert(keysName, {"code"}).values({code}).execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));
    if (fixture.supportsInsertResults())
    {
        const auto secondCode = QStringLiteral("22222222-2222-3333-4444-555555555555");
        const auto key = textKey.insert(keysName, {"code"}).values({secondCode})
                                .returning({"code", "label`text"}).execute();
        QVERIFY2(key.succeeded(), qPrintable(key.error.text()));
        QCOMPARE(key.rows.size(), 1);
        QCOMPARE(QUuid(key.rows.constFirst().value("code").toString()), QUuid(secondCode));
        QVERIFY(key.rows.constFirst().contains("label`text"));
        QVERIFY(key.rows.constFirst().value("label`text").isNull());
    }
}

// One row per engine and value case: a driver that cannot carry a case skips
// that row alone, visibly in the log, and every other case still runs.
void RegressionTest::roundtrip_data()
{
    QTest::addColumn<QString>("engine");
    QTest::addColumn<QString>("name");
    for (const char* engine : {"sqlite", "postgresql", "sqlserver"})
    {
        for (const ValueCase& testCase : valueCases())
        {
            QTest::newRow(qPrintable(QStringLiteral("%1/%2").arg(QLatin1String(engine), QLatin1String(testCase.name))))
                << QString::fromLatin1(engine) << QString::fromLatin1(testCase.name);
        }
    }
}

void RegressionTest::roundtrip()
{
    QFETCH(QString, engine);
    QFETCH(QString, name);

    const QVector<ValueCase> cases = valueCases();
    const auto found = std::find_if(cases.cbegin(), cases.cend(),
                                    [&name](const ValueCase& testCase) { return name == QLatin1String(testCase.name); });
    QVERIFY(found != cases.cend());
    const ValueCase& testCase = *found;

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    const QString column = QString::fromLatin1(testCase.column);
    if (!fixture.bindsDateParameters()
        && (column == QLatin1String("day") || column == QLatin1String("moment") || column == QLatin1String("stamp")
            || column == QLatin1String("stamp_instant")))
    {
        QSKIP("this ODBC driver reports SQL Server date, time and datetime2 columns as text and cannot bind "
              "QDate or QTime parameters; Microsoft ODBC Driver 17 or 18 runs these cases");
    }

    QSqlDatabase db = fixture.connection();
    Query query(db);
    const QString tag = QStringLiteral("[%1/%2] ").arg(engine, name);
    const bool wholeSecondTimes = engine == QStringLiteral("sqlserver");
    const bool utcWallClock = engine == QStringLiteral("postgresql");
    const bool sqlite = engine == QStringLiteral("sqlite");
    QString why;

    // What the engine says it stored in the row, in SQL every engine here takes
    const auto storedValue = [&]() {
        StoredValue value;
        QSqlQuery ask(db);
        ask.prepare(QStringLiteral("SELECT CASE WHEN %1 IS NULL THEN 1 ELSE 0 END%2 FROM %3 WHERE k = ?")
                        .arg(column,
                             sqlite ? QStringLiteral(", typeof(%1), length(%1)").arg(column) : QString(),
                             fixture.table()));
        ask.addBindValue(name);
        value.known = ask.exec() && ask.next();
        if (value.known)
        {
            value.isNull = ask.value(0).toInt() == 1;
            if (sqlite)
            {
                value.storageClass = ask.value(1).toString();
                value.length = ask.value(2).isNull() ? -1 : ask.value(2).toLongLong();
            }
        }
        return value;
    };

    // INSERT
    const auto inserted = query.insert(fixture.table(), {"k", column}).values({name, testCase.value}).execute();
    QVERIFY2(inserted.succeeded(), qPrintable(tag + inserted.error.text()));
    QCOMPARE(inserted.rowsAffected, 1);
    QVERIFY(inserted.rows.isEmpty());

    // SELECT the stored value back
    const QList<QVariantMap> stored =
        query.select(fixture.table(), {column}).where(OP::EQ("k", name)).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
    QCOMPARE(stored.size(), 1);
    QVERIFY2(roundTripValueEquals(column, testCase.value, stored.first().value(column), storedValue(),
                                  wholeSecondTimes, utcWallClock, &why),
             qPrintable(tag + why));

    // WHERE with the case value itself selects the row back: typed
    // comparison without trimming or escaping on the way. Except for a blob on
    // SQL Server: QODBC types a bound QByteArray as image, which the server
    // cannot compare with varbinary(max), so a blob is found by its row key there.
    const bool blobCompareRefused = wholeSecondTimes && column == QLatin1String("payload");
    const auto byValue = query.select(fixture.table(), {"k"})
                             .where(testCase.value.isNull() ? OP::IS_NULL(column) : OP::EQ(column, testCase.value))
                             .execute().rows;
    if (blobCompareRefused && !testCase.value.isNull())
    {
        QVERIFY(byValue.isEmpty());
        QVERIFY2(query.hasError() && query.lastError().databaseText().contains(QStringLiteral("image")),
                 qPrintable(tag + query.lastError().text()));
    }
    else
    {
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(byValue.size(), 1);
        QCOMPARE(byValue.first().value(QStringLiteral("k")).toString(), name);
    }

    // UPDATE to the second value, read it back and find it by value
    const auto updated = query.update(fixture.table()).set(column, testCase.second)
                             .where(OP::EQ("k", name))
                             .execute();
    QVERIFY2(updated.succeeded(), qPrintable(tag + updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);

    const QList<QVariantMap> after =
        query.select(fixture.table(), {column}).where(OP::EQ("k", name)).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
    QCOMPARE(after.size(), 1);
    QVERIFY2(roundTripValueEquals(column, testCase.second, after.first().value(column), storedValue(),
                                  wholeSecondTimes, utcWallClock, &why),
             qPrintable(tag + why));

    const auto bySecond = query.select(fixture.table(), {"k"})
                              .where(testCase.second.isNull() ? OP::IS_NULL(column) : OP::EQ(column, testCase.second))
                              .execute().rows;
    if (blobCompareRefused && !testCase.second.isNull())
    {
        QVERIFY(bySecond.isEmpty());
        QVERIFY2(query.hasError() && query.lastError().databaseText().contains(QStringLiteral("image")),
                 qPrintable(tag + query.lastError().text()));
    }
    else
    {
        QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
        QCOMPARE(bySecond.size(), 1);
        QCOMPARE(bySecond.first().value(QStringLiteral("k")).toString(), name);
    }

    // DELETE
    const auto removed = query.deleteFrom(fixture.table()).where(OP::EQ("k", name)).execute();
    QVERIFY2(removed.succeeded(), qPrintable(tag + removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    const QList<QVariantMap> leftover = query.select(fixture.table(), {"k"}).where(OP::EQ("k", name)).execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));
    QCOMPARE(leftover.size(), 0);
}

/***************************************************************************************/

// QDateTime through QPSQL (issue #39), with the semantics the README documents.
// The driver sends every QDateTime as a UTC instant. A timestamptz column keeps
// the instant. A timestamp without a zone has none to keep: PostgreSQL writes
// the instant's wall clock in the session time zone, which the fixture pins to
// UTC as QPSQL itself does from Qt 6.8. Before Qt 6.8 the driver reads that
// zone-less text back as local time, so it is the same instant only where the
// client's zone is the session zone; from 6.8 it comes back in UTC, the same
// instant everywhere. The library binds the value untouched: a direct prepared
// QSqlQuery stores the same text.
void RegressionTest::postgresqlTimestampSemantics()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("postgresql"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    const QSqlDatabase db = fixture.connection();
    Query query(db);
    const QDateTime first(QDate(2026, 3, 14), QTime(15, 9, 26, 123));
    const QDateTime second(QDate(1999, 12, 31), QTime(23, 59, 59, 999));
    qInfo().noquote() << "session TimeZone" << fixture.sessionTimeZone() << "| client zone"
                      << QTimeZone::systemTimeZoneId() << "| client offsets" << first.offsetFromUtc()
                      << second.offsetFromUtc() << "s";
    QCOMPARE(fixture.sessionTimeZone(), QStringLiteral("UTC"));

    const auto storedText = [&db, &fixture](const QString& column, const QString& k) {
        QSqlQuery text(db);
        text.prepare(QStringLiteral("SELECT %1::text FROM %2 WHERE k = ?").arg(column, fixture.table()));
        text.addBindValue(k);
        return text.exec() && text.next() ? text.value(0).toString()
                                           : QStringLiteral("<no row: %1>").arg(text.lastError().databaseText());
    };
    const auto storedRow = [&query, &fixture](const QString& k) {
        return query.select(fixture.table(), {"stamp", "stamp_instant"}).where(OP::EQ("k", k)).execute().rows;
    };

    // INSERT: the builder stores what a direct prepared QSqlQuery stores
    const QString direct = QStringLiteral("direct");
    const QString built = QStringLiteral("builder");
    {
        QSqlQuery insert(db);
        QVERIFY(insert.prepare(QStringLiteral("INSERT INTO %1 (k, stamp, stamp_instant) VALUES (?, ?, ?)")
                                   .arg(fixture.table())));
        insert.addBindValue(direct);
        insert.addBindValue(first);
        insert.addBindValue(first);
        QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));
    }
    QVERIFY(query.insert(fixture.table(), {"k", "stamp", "stamp_instant"}).values({built, first, first}).execute());
    for (const QString& column : {QStringLiteral("stamp"), QStringLiteral("stamp_instant")})
        QCOMPARE(storedText(column, built), storedText(column, direct));

    // SELECT: the UTC wall clock from the column without a zone, the instant from timestamptz.
    // What that wall clock is depends on the client's zone, since the input is local time.
    const auto utcText = [](const QDateTime& dt) { return dt.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")); };
    QCOMPARE(storedText("stamp", built), utcText(first));
    QList<QVariantMap> rows = storedRow(built);
    QCOMPARE(rows.size(), 1);
    const QVariantMap row = rows.first();
    const QDateTime wallClock = row.value(QStringLiteral("stamp")).toDateTime();
    QCOMPARE(wallClock.date(), first.toUTC().date());
    QCOMPARE(wallClock.time(), first.toUTC().time());
    QCOMPARE(row.value(QStringLiteral("stamp_instant")).toDateTime().toMSecsSinceEpoch(),
             first.toMSecsSinceEpoch());
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // read back as UTC: the same instant
    QCOMPARE(wallClock.toMSecsSinceEpoch(), first.toMSecsSinceEpoch());
#else
    // read back as local time: the UTC wall clock taken for local, which is
    // another instant unless the client is in UTC
    QCOMPARE(wallClock.toMSecsSinceEpoch(),
             QDateTime(first.toUTC().date(), first.toUTC().time()).toMSecsSinceEpoch());
#endif

    // UPDATE to another instant, milliseconds included
    QVERIFY(query.update(fixture.table()).set("stamp", second).set("stamp_instant", second).where(OP::EQ("k", built)).execute());
    QCOMPARE(storedText("stamp", built), utcText(second));
    rows = storedRow(built);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().value(QStringLiteral("stamp_instant")).toDateTime().toMSecsSinceEpoch(),
             second.toMSecsSinceEpoch());

    // the typed NULL
    QVERIFY(query.update(fixture.table()).set("stamp", nullDateTime()).set("stamp_instant", nullDateTime())
                .where(OP::EQ("k", built))
                .execute());
    rows = storedRow(built);
    QCOMPARE(rows.size(), 1);
    QVERIFY(rows.first().value(QStringLiteral("stamp")).isNull());
    QVERIFY(rows.first().value(QStringLiteral("stamp_instant")).isNull());

    // found by value in both columns, from any client zone
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).where(OP::EQ("stamp", first)).execute().rows), (QStringList{direct}));
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).where(OP::EQ("stamp_instant", first)).execute().rows),
             (QStringList{direct}));
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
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

    QSqlDatabase db = fixture.connection();
    Query query(db);

    const QVector<QVariantList> rows{
        {QStringLiteral("m1"), QStringLiteral("O'Brien \"q\" \u0416"),
         QVariant::fromValue(qlonglong{5000000000}), true},
        {QStringLiteral("m2"), QStringLiteral("r.id ?"), QVariant::fromValue(qlonglong{-1}), false},
        {QStringLiteral("m3"), QStringLiteral("  padded \n\t"),
         QVariant::fromValue(std::numeric_limits<qlonglong>::min()), true},
    };

    auto insert = query.insert(fixture.table(), {"k", "label", "amount", "flag"});
    const auto inserted = std::move(insert)
                               .values(rows.at(0))
                               .values(rows.at(1))
                               .values(rows.at(2))
                               .execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));
    QCOMPARE(inserted.rowsAffected, 3);
    QVERIFY(inserted.rows.isEmpty());

    // each value must land in its own column of its own row, in row order
    const QList<QVariantMap> stored = query.select(fixture.table(), {"k", "label", "amount", "flag"})
                                     .orderBy(QStringLiteral("k"), Order::ASC)
                                     .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(stored.size(), 3);
    for (int i = 0; i < rows.size(); ++i)
    {
        const QVariantMap row = stored.at(i);
        QCOMPARE(row.value(QStringLiteral("k")).toString(), rows.at(i).at(0).toString());
        QCOMPARE(row.value(QStringLiteral("label")).toString(), rows.at(i).at(1).toString());
        QCOMPARE(row.value(QStringLiteral("amount")).toLongLong(), rows.at(i).at(2).toLongLong());
        QCOMPARE(row.value(QStringLiteral("flag")).toBool(), rows.at(i).at(3).toBool());
    }

    // a value from the middle row in WHERE selects exactly that row
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"})
                            .where(OP::EQ(QStringLiteral("label"), QStringLiteral("r.id ?")))
                            .execute().rows),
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

    Query query(db);
    const QString updatedLabel = QStringLiteral("  \u03A9'updated' \"x\"  ");

    // SET binding before WHERE binding: a swap would match no row and
    // leave the old value in place
    const auto updated = query.update(fixture.table()).set(QStringLiteral("label"), updatedLabel)
                             .where(OP::EQ(QStringLiteral("label"), QStringLiteral("seedB")))
                             .execute();
    QVERIFY2(updated.succeeded(), qPrintable(updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);
    const QList<QVariantMap> relabeled = query.select(fixture.table(), {"k"})
                                       .where(OP::EQ(QStringLiteral("label"), updatedLabel))
                                       .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(relabeled), QStringList{QStringLiteral("uB")});
    const QList<QVariantMap> stale = query.select(fixture.table(), {"k"})
                                   .where(OP::EQ(QStringLiteral("label"), QStringLiteral("seedB")))
                                   .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(stale), QStringList{});

    // compound WHERE with IN: two rows change, the third stays
    const auto widened = query.update(fixture.table()).set(QStringLiteral("amount"), 99)
                             .where(OP::IN(QStringLiteral("k"),
                                           QVariantList{QStringLiteral("uA"), QStringLiteral("uC")}))
                             .execute();
    QVERIFY2(widened.succeeded(), qPrintable(widened.error.text()));
    QCOMPARE(widened.rowsAffected, 2);
    const QList<QVariantMap> amountA = query.select(fixture.table(), {"amount"})
                                     .where(OP::EQ(QStringLiteral("k"), QStringLiteral("uA")))
                                     .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(amountA.size(), 1);
    QCOMPARE(amountA.first().value(QStringLiteral("amount")).toLongLong(), qlonglong{99});
    const QList<QVariantMap> amountB = query.select(fixture.table(), {"amount"})
                                     .where(OP::EQ(QStringLiteral("k"), QStringLiteral("uB")))
                                     .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(amountB.size(), 1);
    QCOMPARE(amountB.first().value(QStringLiteral("amount")).toLongLong(), qlonglong{20});

    // UPDATE to a typed NULL, then IS NULL finds it
    const auto nulled = query.update(fixture.table()).set(QStringLiteral("label"), nullString())
                             .where(OP::EQ(QStringLiteral("k"), QStringLiteral("uA")))
                             .execute();
    QVERIFY2(nulled.succeeded(), qPrintable(nulled.error.text()));
    QCOMPARE(nulled.rowsAffected, 1);
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"})
                            .where(OP::IS_NULL(QStringLiteral("label")))
                            .execute().rows),
             QStringList{QStringLiteral("uA")});

    // DELETE
    const auto removed = query.deleteFrom(fixture.table()).where(OP::EQ(QStringLiteral("k"), QStringLiteral("uC"))).execute();
    QVERIFY2(removed.succeeded(), qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 1);
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).orderBy(QStringLiteral("k"), Order::ASC).execute().rows),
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

    Query query(db);
    const auto grouping = [&omega, big] {
        return (OP::EQ(QStringLiteral("label"), omega)
                || OP::GT(QStringLiteral("amount"), QVariant::fromValue(big)))
            && OP::EQ(QStringLiteral("flag"), true);
    };

    // the grouping decides which rows match: with the flag conjunct bound
    // into only one branch, n3 and n4 would appear as well
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"})
                            .where(grouping())
                            .orderBy(QStringLiteral("k"), Order::ASC)
                            .execute().rows),
             (QStringList{QStringLiteral("n1"), QStringLiteral("n2")}));

    // NOT over a compound clause
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"})
                            .where(!(OP::EQ(QStringLiteral("label"), omega)
                                     || OP::GT(QStringLiteral("amount"), QVariant::fromValue(big))))
                            .orderBy(QStringLiteral("k"), Order::ASC)
                            .execute().rows),
             QStringList{QStringLiteral("n5")});

    // IN inside an AND
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"})
                            .where(OP::EQ(QStringLiteral("flag"), true)
                                   && OP::IN(QStringLiteral("label"),
                                             QVariantList{QStringLiteral("alpha")}))
                            .orderBy(QStringLiteral("k"), Order::ASC)
                            .execute().rows),
             (QStringList{QStringLiteral("n2"), QStringLiteral("n5")}));

    // empty IN is deterministically false, not a broken query
    const QList<QVariantMap> emptyIn = query.select(fixture.table(), {"k"})
                                     .where(OP::IN(QStringLiteral("label"), QVariantList{})
                                            && OP::EQ(QStringLiteral("flag"), true))
                                     .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(emptyIn), QStringList{});

    // SQL three-valued semantics: a comparison bound to NULL never
    // matches, not even a stored NULL
    const QList<QVariantMap> nullCompared = query.select(fixture.table(), {"k"})
                                          .where(OP::EQ(QStringLiteral("label"), nullString()))
                                          .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(nullCompared), QStringList{});

    // IS NULL finds the stored NULL
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"})
                            .where(OP::IS_NULL(QStringLiteral("label")))
                            .execute().rows),
             QStringList{QStringLiteral("n6")});

    // DELETE with the same nested clause, then only the unmatched rows stay
    const auto removed = query.deleteFrom(fixture.table()).where(grouping()).execute();
    QVERIFY2(removed.succeeded(), qPrintable(removed.error.text()));
    QCOMPARE(removed.rowsAffected, 2);
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).orderBy(QStringLiteral("k"), Order::ASC).execute().rows),
             (QStringList{QStringLiteral("n3"), QStringLiteral("n4"), QStringLiteral("n5"),
                          QStringLiteral("n6")}));
}

/***************************************************************************************/
// The typed writes (issue #33). Compilation only: no connection, no driver.

void RegressionTest::typedWriteCompilation()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    const RegValues t(QStringLiteral("reg"));
    const RegValues aliased(QStringLiteral("reg"), QStringLiteral("r"));
    QString why;

    // SET in call order, label, amount, flag, which is not alphabetical: the 7 is
    // widened to the column's qlonglong, the NULL is the bool column's own, and the
    // WHERE bindings follow the SET ones
    auto update = Updater(t)
        .set(t.label, QStringLiteral("O'Brien"))
        .set(t.amount, 7)
        .set(t.flag, sqlNull)
        .where(t.k == QStringLiteral("m2") || t.amount > 5);
    const QVariantList updateBindings{QStringLiteral("O'Brien"), QVariant::fromValue(qlonglong{7}), nullBool(),
                                      QStringLiteral("m2"), QVariant::fromValue(qlonglong{5})};
    const QString postgresSql = QStringLiteral(
        "UPDATE \"reg\" SET \"label\" = ?, \"amount\" = ?, \"flag\" = ? "
        "WHERE (\"reg\".\"k\" = ?) OR (\"reg\".\"amount\" > ?);");
    QVERIFY2(matchesStatement(update.build(), postgresSql, updateBindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::PostgreSQL), postgresSql, updateBindings, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::SQLite), QStringLiteral(
        "UPDATE \"reg\" SET \"label\" = ?, \"amount\" = ?, \"flag\" = ? "
        "WHERE (`reg`.`k` = ?) OR (`reg`.`amount` > ?);"), updateBindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(update.build(Dialect::SqlServer), QStringLiteral(
        "UPDATE [reg] SET [label] = ?, [amount] = ?, [flag] = ? "
        "WHERE ([reg].[k] = ?) OR ([reg].[amount] > ?);"), updateBindings, &why), qPrintable(why));

    // The exact-order check means what it says here too: a SET value swapped with a
    // WHERE value, or a value where the statement binds a NULL, is caught
    auto swapped = updateBindings;
    std::swap(swapped[0], swapped[3]);
    QVERIFY2(!matchesStatement(update.build(), postgresSql, swapped, &why),
             qPrintable(QStringLiteral("a SET/WHERE binding swap was accepted: %1").arg(why)));
    auto filled = updateBindings;
    filled[2] = false;
    QVERIFY2(!matchesStatement(update.build(), postgresSql, filled, &why),
             "a value where the statement binds a NULL was accepted");

    auto remove = Deleter(t).where(t.k == QStringLiteral("m1"));
    const QVariantList keyBinding{QStringLiteral("m1")};
    QVERIFY2(matchesStatement(remove.build(), QStringLiteral("DELETE FROM \"reg\" WHERE \"reg\".\"k\" = ?;"),
                               keyBinding, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::SQLite), QStringLiteral("DELETE FROM \"reg\" WHERE `reg`.`k` = ?;"),
                               keyBinding, &why), qPrintable(why));
    QVERIFY2(matchesStatement(remove.build(Dialect::SqlServer), QStringLiteral("DELETE FROM [reg] WHERE [reg].[k] = ?;"),
                               keyBinding, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Deleter(t).allRows().build(), QStringLiteral("DELETE FROM \"reg\";"), {}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Deleter(t).allRows().build(Dialect::SqlServer), QStringLiteral("DELETE FROM [reg];"),
                               {}, &why), qPrintable(why));

    // The refusals that are the same on every dialect
    const auto refusal = [](const CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<CompileError>(&result);
        return error && error->message.contains(expected);
    };
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
    {
        QVERIFY2(refusal(Updater(aliased).set(t.label, QStringLiteral("x")).where(t.k == QStringLiteral("m1"))
                              .build(dialect), QStringLiteral("aliased")),
                 "an aliased UPDATE target compiled");
        QVERIFY2(refusal(Deleter(aliased).where(t.k == QStringLiteral("m1")).build(dialect), QStringLiteral("aliased")),
                 "an aliased DELETE target with a predicate compiled");
        QVERIFY2(refusal(Deleter(aliased).allRows().build(dialect), QStringLiteral("aliased")),
                 "an aliased DELETE target with allRows() compiled");
        QVERIFY2(refusal(Updater(t).set(t.label, QStringLiteral("x")).build(dialect), QStringLiteral("without where()")),
                 "an UPDATE without a predicate compiled");
        QVERIFY2(refusal(Deleter(t).build(dialect), QStringLiteral("without where()")),
                 "a DELETE without a predicate compiled");
    }

    // An alias that spells the target's own name is another reference, typed or dynamic:
    // the column keeps where it came from
    const RegValues disguised(QStringLiteral("reg"), QStringLiteral("reg"));
    QVERIFY2(refusal(Updater(t).set(disguised.label, QStringLiteral("x")).allRows().build(),
                     QStringLiteral("reg.label")),
             "a typed column of an aliased reference spelled like the target compiled into SET");
    QVERIFY2(refusal(Updater(t).set(TableRef(QStringLiteral("roles")).as(QStringLiteral("reg"))[QStringLiteral("label")],
                                    QStringLiteral("x"))
                          .allRows()
                          .build(),
                     QStringLiteral("reg.label")),
             "a dynamic column of an aliased reference spelled like the target compiled into SET");

    // One column assigned twice: SQLite folds ASCII case, so LABEL is label there; the
    // quoted names stay distinct on PostgreSQL, and whether they do on SQL Server is the
    // collation's, which is not guessed
    const auto twice = Updater(t).set(t.table["label"], QStringLiteral("first")).set(t.table["LABEL"], QStringLiteral("second")).allRows();
    const QVariantList both{QStringLiteral("first"), QStringLiteral("second")};
    QVERIFY2(refusal(twice.build(Dialect::SQLite), QStringLiteral("Duplicate SET column: LABEL")),
             "label and LABEL compiled as two columns for SQLite");
    QVERIFY2(matchesStatement(twice.build(), QStringLiteral("UPDATE \"reg\" SET \"label\" = ?, \"LABEL\" = ?;"),
                               both, &why), qPrintable(why));
    QVERIFY2(matchesStatement(twice.build(Dialect::SqlServer), QStringLiteral("UPDATE [reg] SET [label] = ?, [LABEL] = ?;"),
                               both, &why), qPrintable(why));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::typed_write_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::typed_write_roundtrip()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    QString seedError;
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"wA", QStringLiteral("seedA"), 10, true},
                       {"wB", QStringLiteral("seedB"), 20, false},
                       {"wC", QStringLiteral("seedC"), 30, true}},
                      &seedError),
             qPrintable(seedError));

    Query query(db);
    const RegValues t(fixture.table());
    const RegValues other(fixture.table(), QStringLiteral("o"));
    const RegValues aliased(fixture.table(), QStringLiteral("w"));
    const QString tag = QStringLiteral("[%1] ").arg(engine);

    // The table as text: k, label, amount and flag per row in k order, a NULL spelled out
    const auto table = [&] {
        QStringList rows;
        const QList<QVariantMap> stored = query.select(fixture.table(), {"k", "label", "amount", "flag"})
                                          .orderBy(QStringLiteral("k"), Order::ASC)
                                          .execute().rows;
        for (const QVariantMap& row : stored)
        {
            const QVariantMap fields = row;
            const auto cell = [&fields](const QString& column, auto show) {
                const QVariant value = fields.value(column);
                return value.isNull() ? QStringLiteral("NULL") : show(value);
            };
            rows.append(QStringLiteral("%1|%2|%3|%4").arg(
                cell(QStringLiteral("k"), [](const QVariant& value) { return value.toString(); }),
                cell(QStringLiteral("label"), [](const QVariant& value) { return value.toString(); }),
                cell(QStringLiteral("amount"), [](const QVariant& value) { return QString::number(value.toLongLong()); }),
                cell(QStringLiteral("flag"), [](const QVariant& value) { return QString::number(value.toBool()); })));
        }
        return rows;
    };
    QCOMPARE(table(), (QStringList{"wA|seedA|10|1", "wB|seedB|20|0", "wC|seedC|30|1"}));

    // SET in call order, a widened integer and a typed NULL; the compound WHERE takes
    // two rows and leaves the third alone
    const auto updated = query.update(t)
                             .set(t.label, QStringLiteral("w're \"updated\" \u0416"))
                             .set(t.amount, 25)
                             .set(t.flag, sqlNull)
                             .where(t.k == QStringLiteral("wA") || (t.amount > 15 && t.flag == true))
                             .execute();
    QVERIFY2(updated.succeeded(), qPrintable(tag + updated.error.text()));
    QCOMPARE(updated.rowsAffected, 2);
    QCOMPARE(table(), (QStringList{"wA|w're \"updated\" \u0416|25|NULL", "wB|seedB|20|0",
                                   "wC|w're \"updated\" \u0416|25|NULL"}));

    // The NULL is a stored NULL: isNull() finds it, a comparison with true does not
    QSet<QString> flagged;
    for (const QVariantMap& row : query.select(fixture.table(), {"k"}).where(t.flag.isNull()).execute().rows)
        flagged.insert(row.value(QStringLiteral("k")).toString());
    QCOMPARE(flagged, (QSet<QString>{QStringLiteral("wA"), QStringLiteral("wC")}));
    QVERIFY(query.select(fixture.table(), {"k"}).where(t.flag == true).execute().rows.isEmpty());
    QVERIFY2(!query.hasError(), qPrintable(tag + query.lastError().text()));

    // NOT NULL is the database's call: the typed NULL reaches it and comes back as its error
    const auto nullKey = query.update(t).set(t.k, sqlNull).where(t.k == QStringLiteral("wB")).execute();
    QCOMPARE(nullKey.status, ExecutionResult::Status::ExecError);
    QVERIFY2(!nullKey.error.databaseText().isEmpty(), qPrintable(tag + nullKey.error.text()));

    // DELETE by a typed predicate
    const auto removed = query.deleteFrom(t).where(t.amount >= 25).execute();
    QVERIFY2(removed.succeeded(), qPrintable(tag + removed.error.text()));
    QCOMPARE(removed.rowsAffected, 2);
    QCOMPARE(table(), (QStringList{"wB|seedB|20|0"}));

    // What the build refuses leaves the rest intact: an aliased target, a column of
    // another reference, a duplicate, nothing to set, no predicate
    QSqlBuilder::ExecutionResult refusal{ExecutionResult::Status::Success, QSqlError(), -1};
    QVERIFY2(refusedWrite(query.update(aliased).set(t.flag, true).where(t.k == QStringLiteral("wB")),
                          QStringLiteral("aliased"), &refusal), qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.deleteFrom(aliased).where(t.k == QStringLiteral("wB")), QStringLiteral("aliased"), &refusal),
             qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.deleteFrom(aliased).allRows(), QStringLiteral("aliased"), &refusal),
             qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.update(t).set(other.flag, true).where(t.k == QStringLiteral("wB")),
                          QStringLiteral("another table reference"), &refusal), qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.update(t).set(t.flag, true).set(t.flag, false).where(t.k == QStringLiteral("wB")),
                          QStringLiteral("Duplicate SET column: flag"), &refusal), qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.update(t).where(t.k == QStringLiteral("wB")), QStringLiteral("at least one set()"),
                          &refusal), qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.update(t).set(t.flag, true), QStringLiteral("without where()"), &refusal),
             qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.deleteFrom(t), QStringLiteral("without where()"), &refusal),
             qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.update(t).set("flag", true).set(t.flag, false).where(t.k == QStringLiteral("wB")),
                          QStringLiteral("Duplicate SET column: flag"), &refusal), qPrintable(tag + refusal.error.text()));
    // an alias that spells the target's own name is another reference, typed or dynamic
    const RegValues disguised(fixture.table(), fixture.table());
    QVERIFY2(refusedWrite(query.update(t).set(disguised.label, QStringLiteral("Ghost")).where(t.k == QStringLiteral("wB")),
                          QStringLiteral("another table reference"), &refusal), qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.update(t)
                              .set(QSqlBuilder::TableRef(fixture.table()).as(fixture.table())[QStringLiteral("label")],
                                   QStringLiteral("Ghost"))
                              .where(t.k == QStringLiteral("wB")),
                          QStringLiteral("another table reference"), &refusal), qPrintable(tag + refusal.error.text()));
    // ...and on SQLite the same column under another case of its ASCII letters; elsewhere
    // both quoted names compile, and what the engine then says about them is its own
    auto twice = query.update(t).set(t.label, QStringLiteral("first")).set(t.table["LABEL"], QStringLiteral("second"))
                     .where(t.k == QStringLiteral("wB"));
    if (engine == QStringLiteral("sqlite"))
        QVERIFY2(refusedWrite(std::move(twice), QStringLiteral("Duplicate SET column: LABEL"), &refusal),
                 qPrintable(tag + refusal.error.text()));
    else
        QVERIFY(std::holds_alternative<CompiledQuery>(twice.build()));
    QCOMPARE(table(), (QStringList{"wB|seedB|20|0"}));

    // ...and inside a transaction a refused write is a failure like any other
    const auto tx = query.transact([&] {
        QVERIFY(query.update(t).set(t.label, QStringLiteral("Ghost")).where(t.k == QStringLiteral("wB")).execute());
        QVERIFY(refusedWrite(query.deleteFrom(t), QStringLiteral("without where()"), &refusal));
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(table(), (QStringList{"wB|seedB|20|0"}));

    // The explicit full-table forms
    const auto all = query.update(t).set(t.flag, true).allRows().execute();
    QVERIFY2(all.succeeded(), qPrintable(tag + all.error.text()));
    QCOMPARE(all.rowsAffected, 1);
    QCOMPARE(table(), (QStringList{"wB|seedB|20|1"}));
    const auto purged = query.deleteFrom(t).allRows().execute();
    QVERIFY2(purged.succeeded(), qPrintable(tag + purged.error.text()));
    QCOMPARE(purged.rowsAffected, 1);
    QCOMPARE(table(), QStringList());
}

/***************************************************************************************/
// The typed insert (issue #41). Compilation only: no connection, no driver.

void RegressionTest::typedInsertCompilation()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    const RegValues t(QStringLiteral("reg"));
    const RegValues aliased(QStringLiteral("reg"), QStringLiteral("r"));
    const RegValues disguised(QStringLiteral("reg"), QStringLiteral("reg"));
    QString why;

    // Fields in the order given, k, label, amount, flag, which is not alphabetical; rows
    // in the order of the calls; the 7 widened to the column's qlonglong, the NULLs typed by
    // their columns
    auto insert = TypedInserter(t, t.k, t.label, t.amount, t.flag)
                      .values(QStringLiteral("m1"), QStringLiteral("O'Brien"), 7, true)
                      .values(QStringLiteral("m2"), QStringLiteral("r.id"), sqlNull, false);
    const QVariantList bindings{QStringLiteral("m1"), QStringLiteral("O'Brien"), QVariant::fromValue(qlonglong{7}), true,
                                QStringLiteral("m2"), QStringLiteral("r.id"), nullLongLong(), false};
    const QString sql = QStringLiteral(
        "INSERT INTO \"reg\" (\"k\", \"label\", \"amount\", \"flag\") VALUES (?, ?, ?, ?), (?, ?, ?, ?);");
    QVERIFY2(matchesStatement(insert.build(), sql, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(insert.build(Dialect::SQLite), sql, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(insert.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [reg] ([k], [label], [amount], [flag]) VALUES (?, ?, ?, ?), (?, ?, ?, ?);"),
                               bindings, &why), qPrintable(why));

    // The exact-order check means what it says here too: a value of one row swapped with
    // one of another, across rows, is caught
    auto swapped = bindings;
    std::swap(swapped[2], swapped[5]);
    QVERIFY2(!matchesStatement(insert.build(), sql, swapped, &why),
             qPrintable(QStringLiteral("a value swapped across rows was accepted: %1").arg(why)));

    // returning(): the dialect's syntax, as the string form gets it
    auto returned = TypedInserter(t, t.k, t.label).values(QStringLiteral("m1"), QStringLiteral("x")).returning({t.id, t.k});
    const QVariantList row{QStringLiteral("m1"), QStringLiteral("x")};
    QVERIFY2(matchesStatement(returned.build(), QStringLiteral(
        "INSERT INTO \"reg\" (\"k\", \"label\") VALUES (?, ?) RETURNING \"id\", \"k\";"), row, &why), qPrintable(why));
    QVERIFY2(matchesStatement(returned.build(Dialect::SQLite), QStringLiteral(
        "INSERT INTO \"reg\" (\"k\", \"label\") VALUES (?, ?) RETURNING `id`, `k`;"), row, &why), qPrintable(why));
    QVERIFY2(matchesStatement(returned.build(Dialect::SqlServer), QStringLiteral(
        "INSERT INTO [reg] ([k], [label]) OUTPUT INSERTED.[id], INSERTED.[k] VALUES (?, ?);"), row, &why),
             qPrintable(why));

    // The refusals that are the same on every dialect
    const auto refusal = [](const CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<CompileError>(&result);
        return error && error->message.contains(expected);
    };
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
        QVERIFY2(refusal(TypedInserter(aliased, aliased.k).values(QStringLiteral("x")).build(dialect), QStringLiteral("aliased")),
                 "an aliased INSERT target compiled");
    QVERIFY2(refusal(TypedInserter(t, disguised.label).values(QStringLiteral("x")).build(), QStringLiteral("reg.label")),
             "a column of an aliased reference spelled like the target compiled into the fields");
    // the same field twice: on SQLite by its ASCII case too, elsewhere by the exact name
    QVERIFY2(refusal(TypedInserter(t, t.k, t.k).values(QStringLiteral("a"), QStringLiteral("b")).build(),
                     QStringLiteral("Duplicate INSERT column: k")),
             "the same field twice compiled");
    const Column<QString> upper(t.table, QStringLiteral("LABEL"));
    QVERIFY2(refusal(TypedInserter(t, t.label, upper).values(QStringLiteral("a"), QStringLiteral("b")).build(Dialect::SQLite),
                     QStringLiteral("Duplicate INSERT column: LABEL")),
             "label and LABEL compiled as two fields for SQLite");
    QVERIFY2(matchesStatement(TypedInserter(t, t.label, upper).values(QStringLiteral("a"), QStringLiteral("b")).build(),
                               QStringLiteral("INSERT INTO \"reg\" (\"label\", \"LABEL\") VALUES (?, ?);"),
                               QVariantList{QStringLiteral("a"), QStringLiteral("b")}, &why), qPrintable(why));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::typed_insert_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::typed_insert_roundtrip()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    const RegValues t(fixture.table());
    const RegValues disguised(fixture.table(), fixture.table());
    const RegValues aliased(fixture.table(), QStringLiteral("w"));
    const QString tag = QStringLiteral("[%1] ").arg(engine);

    // A stored row by key, label, amount and flag as text, a NULL spelled out; the fixture
    // table holds this test's rows alone
    const auto stored = [&](const QString& k) {
        const QList<QVariantMap> rows = query.select(fixture.table(), {"label", "amount", "flag"}).where(OP::EQ(QStringLiteral("k"), k)).execute().rows;
        if (rows.size() != 1)
            return QStringLiteral("<%1 rows>").arg(rows.size());
        const QVariantMap fields = rows.constFirst();
        const auto cell = [&fields](const QString& column, auto show) {
            const QVariant value = fields.value(column);
            return value.isNull() ? QStringLiteral("NULL") : show(value);
        };
        return QStringLiteral("%1|%2|%3").arg(
            cell(QStringLiteral("label"), [](const QVariant& value) { return value.toString(); }),
            cell(QStringLiteral("amount"), [](const QVariant& value) { return QString::number(value.toLongLong()); }),
            cell(QStringLiteral("flag"), [](const QVariant& value) { return QString::number(value.toBool()); }));
    };
    const auto count = [&] { return query.select(fixture.table(), {"k"}).execute().rows.size(); };

    // A plain row, then a bulk one with a widened integer, an empty string and typed NULLs
    const auto first = query.insert(t, t.k, t.label, t.amount, t.flag)
                           .values(QStringLiteral("x1"), QStringLiteral("typed"), 7, true)
                           .execute();
    QVERIFY2(first.succeeded(), qPrintable(tag + first.error.text()));
    QCOMPARE(first.rowsAffected, 1);
    QVERIFY(first.rows.isEmpty());
    const auto bulk = query.insert(t, t.k, t.label, t.amount, t.flag)
                          .values(QStringLiteral("x2"), sqlNull, sqlNull, false)
                          .values(QStringLiteral("x3"), QStringLiteral(""), 9, true)
                          .execute();
    QVERIFY2(bulk.succeeded(), qPrintable(tag + bulk.error.text()));
    QCOMPARE(bulk.rowsAffected, 2);
    QCOMPARE(stored(QStringLiteral("x1")), QStringLiteral("typed|7|1"));
    QCOMPARE(stored(QStringLiteral("x2")), QStringLiteral("NULL|NULL|0"));
    QCOMPARE(stored(QStringLiteral("x3")), QStringLiteral("|9|1"));

    // NOT NULL is the database's call: the typed NULL reaches it and comes back as its error
    const auto nullKey = query.insert(t, t.k, t.label).values(sqlNull, QStringLiteral("x")).execute();
    QCOMPARE(nullKey.status, ExecutionResult::Status::ExecError);
    QVERIFY2(!nullKey.error.databaseText().isEmpty(), qPrintable(tag + nullKey.error.text()));
    QCOMPARE(count(), 3);

    // returning(): by key and by value, without assuming the order; a typed NULL comes back
    // as one, and the count is the driver's to report for an INSERT ... OUTPUT
    auto pendingReturn = query.insert(t, t.k, t.label).values(QStringLiteral("x4"), QStringLiteral("returned")).returning({t.id, t.k});
    if (!fixture.supportsInsertResults())
    {
        QVERIFY(std::holds_alternative<CompileError>(pendingReturn.build()));
        QCOMPARE(count(), 3);
    }
    else
    {
        const auto single = std::move(pendingReturn).execute();
        QVERIFY2(single.succeeded(), qPrintable(tag + single.error.text()));
        QCOMPARE(single.rowsAffected, fixture.reportsAffectedRowsWithOutput() ? 1 : -1);
        QCOMPARE(single.rows.size(), 1);
        QCOMPARE(single.rows.constFirst().value(QStringLiteral("k")).toString(), QStringLiteral("x4"));
        const QList<QVariantMap> byKey = query.select(fixture.table(), {"id"}).where(OP::EQ(QStringLiteral("k"), QStringLiteral("x4"))).execute().rows;
        QCOMPARE(single.rows.constFirst().value(QStringLiteral("id")).toLongLong(),
                 byKey.constFirst().value(QStringLiteral("id")).toLongLong());

        const auto many = query.insert(t, t.k, t.label)
                              .values(QStringLiteral("x5"), QStringLiteral("a"))
                              .values(QStringLiteral("x6"), sqlNull)
                              .returning({t.k, t.label})
                              .execute();
        QVERIFY2(many.succeeded(), qPrintable(tag + many.error.text()));
        QCOMPARE(many.rows.size(), 2);
        QVariantMap byName;
        for (const QVariantMap& row : many.rows)
            byName.insert(row.value(QStringLiteral("k")).toString(), row.value(QStringLiteral("label")));
        QCOMPARE(byName.value(QStringLiteral("x5")).toString(), QStringLiteral("a"));
        QVERIFY(byName.value(QStringLiteral("x6")).isNull());
        QCOMPARE(stored(QStringLiteral("x6")), QStringLiteral("NULL|NULL|NULL"));

        const auto none = query.insert(t, t.k, t.label).values(QStringLiteral("x4"), QStringLiteral("again")).execute();
        QVERIFY2(none.succeeded(), qPrintable(tag + none.error.text()));
    }
    QCOMPARE(count(), fixture.supportsInsertResults() ? 7 : 3);

    // A builder retained from a temporary Query outlives it: the statement keeps the context
    auto pending = Query(db).insert(t, t.k, t.label).values(QStringLiteral("x7"), QStringLiteral("retained"));
    const auto retained = std::move(pending).execute();
    QVERIFY2(retained.succeeded(), qPrintable(tag + retained.error.text()));
    QCOMPARE(stored(QStringLiteral("x7")), QStringLiteral("retained|NULL|NULL"));

    // What the build refuses leaves the data intact
    const int before = count();
    QVERIFY2(refusedTypedInsert(query.insert(aliased, aliased.k).values(QStringLiteral("Ghost")), QStringLiteral("aliased")),
             qPrintable(tag + query.lastError().text()));
    QVERIFY2(refusedTypedInsert(query.insert(t, disguised.label).values(QStringLiteral("Ghost")),
                                QStringLiteral("another table reference")),
             qPrintable(tag + query.lastError().text()));
    QVERIFY2(refusedTypedInsert(query.insert(t, t.k, t.k).values(QStringLiteral("Ghost"), QStringLiteral("Twice")),
                                QStringLiteral("Duplicate INSERT column: k")),
             qPrintable(tag + query.lastError().text()));
    // ...and in the returned columns; where the engine cannot return columns at all, that is
    // what the build says first
    const bool returnsRows = fixture.supportsInsertResults();
    QVERIFY2(refusedTypedInsert(query.insert(t, t.k).values(QStringLiteral("Ghost")).returning({t.id, disguised.label}),
                                returnsRows ? QStringLiteral("another table reference") : QStringLiteral("3.35")),
             qPrintable(tag + query.lastError().text()));
    QVERIFY2(refusedTypedInsert(query.insert(t, t.k).values(QStringLiteral("Ghost")).returning({}),
                                returnsRows ? QStringLiteral("returning() requires at least one column")
                                            : QStringLiteral("3.35")),
             qPrintable(tag + query.lastError().text()));
    QCOMPARE(count(), before);

    // ...and inside a transaction a refused insert is a failure like any other
    const auto tx = query.transact([&] {
        QVERIFY(query.insert(t, t.k).values(QStringLiteral("Ghost")).execute());
        QVERIFY(refusedTypedInsert(query.insert(t, t.k, t.k).values(QStringLiteral("Ghost"), QStringLiteral("Twice")),
                                   QStringLiteral("Duplicate INSERT column: k")));
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(count(), before);
}

/***************************************************************************************/
// The everyday predicates (issue #45). Compilation only: no connection, no driver.

void RegressionTest::predicateCompilation()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    const RegValues t(QStringLiteral("reg"));
    const RegValues aliased(QStringLiteral("reg"), QStringLiteral("r"));
    QString why;

    // The four predicates of a declared table in one WHERE, one of them negated: the SQL per
    // dialect, and the bindings in SQL order, the two bounds of BETWEEN included
    auto select = Selector(aliased, {aliased.k})
                      .where(aliased.label.like("O'B%") && aliased.amount.between(7, 7000000000)
                             && !aliased.k.notIn({"m1", QString("m2")}) && aliased.label.isNotNull());
    const QVariantList bindings{QStringLiteral("O'B%"), QVariant::fromValue(qlonglong{7}),
                                QVariant::fromValue(qlonglong{7000000000}), QStringLiteral("m1"),
                                QStringLiteral("m2")};
    const QString postgres = QStringLiteral(
        "SELECT \"r\".\"k\" FROM \"reg\" AS \"r\" WHERE (((\"r\".\"label\" LIKE ?) AND (\"r\".\"amount\" BETWEEN ? AND ?)) "
        "AND (NOT (NOT (\"r\".\"k\" IN (?, ?))))) AND (NOT (\"r\".\"label\" IS NULL));");
    QVERIFY2(matchesStatement(select.build(), postgres, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::PostgreSQL), postgres, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"r\".\"k\" FROM \"reg\" AS \"r\" WHERE (((`r`.`label` LIKE ?) AND (`r`.`amount` BETWEEN ? AND ?)) "
        "AND (NOT (NOT (`r`.`k` IN (?, ?))))) AND (NOT (`r`.`label` IS NULL));"), bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [r].[k] FROM [reg] AS [r] WHERE ((([r].[label] LIKE ?) AND ([r].[amount] BETWEEN ? AND ?)) "
        "AND (NOT (NOT ([r].[k] IN (?, ?))))) AND (NOT ([r].[label] IS NULL));"), bindings, &why), qPrintable(why));

    // The exact-order check means what it says here too: the two bounds swapped, or the
    // pattern where a bound goes, is caught
    auto swapped = bindings;
    std::swap(swapped[1], swapped[2]);
    QVERIFY2(!matchesStatement(select.build(), postgres, swapped, &why),
             qPrintable(QStringLiteral("the BETWEEN bounds swapped was accepted: %1").arg(why)));
    std::swap(swapped[0], swapped[1]);
    QVERIFY2(!matchesStatement(select.build(), postgres, swapped, &why),
             qPrintable(QStringLiteral("the pattern in a bound's place was accepted: %1").arg(why)));

    // Each predicate alone, by a name and by a reference: an empty NOT IN is true and binds
    // nothing, and a NULL in a list is a bound NULL like any other
    const auto null = nullLongLong();
    QVERIFY2(matchesStatement(OP::LIKE("reg.label", QStringLiteral("O'B%")).build(),
                              QStringLiteral("\"reg\".\"label\" LIKE ?"),
                              QVariantList{QStringLiteral("O'B%")}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(OP::BETWEEN(ColumnRef("amount"), QVariant::fromValue(qlonglong{1}),
                                          QVariant::fromValue(qlonglong{2}))
                                  .build(),
                              QStringLiteral("\"amount\" BETWEEN ? AND ?"),
                              QVariantList{QVariant::fromValue(qlonglong{1}),
                                           QVariant::fromValue(qlonglong{2})}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(OP::BETWEEN("reg.amount", null, 2).build(),
                              QStringLiteral("\"reg\".\"amount\" BETWEEN ? AND ?"), QVariantList{null, 2}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(OP::NOT_IN("k", QVariantList{QStringLiteral("m1"), nullString()}).build(),
                              QStringLiteral("NOT (\"k\" IN (?, ?))"),
                              QVariantList{QStringLiteral("m1"), nullString()}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(OP::NOT_IN(ColumnRef("k"), QVariantList{}).build(), QStringLiteral("NOT (1 = 0)"),
                              {}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(OP::IS_NOT_NULL("reg.label").build(),
                              QStringLiteral("NOT (\"reg\".\"label\" IS NULL)"), {}, &why), qPrintable(why));

    // A statement takes them as it takes any clause: SET binds before the WHERE, and a SELECT
    // through the SQL Server dialect gets its brackets
    QVERIFY2(matchesStatement(Updater(t).set(t.flag, true).where(t.amount.between(1, 2)).build(Dialect::SqlServer),
                              QStringLiteral("UPDATE [reg] SET [flag] = ? WHERE [reg].[amount] BETWEEN ? AND ?;"),
                              QVariantList{true, QVariant::fromValue(qlonglong{1}),
                                           QVariant::fromValue(qlonglong{2})}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Deleter(t).where(t.label.like("O'B%")).build(Dialect::SQLite),
                              QStringLiteral("DELETE FROM \"reg\" WHERE `reg`.`label` LIKE ?;"),
                              QVariantList{QStringLiteral("O'B%")}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector("reg", {"k"}).where(OP::BETWEEN("amount", 1, 2)).build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[k] FROM [reg] WHERE [amount] BETWEEN ? AND ?;"),
                              QVariantList{1, 2}, &why), qPrintable(why));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::predicate_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::predicate_roundtrip()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    QString seedError;
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"p1", QStringLiteral("Ann"), 10, true},
                       {"p2", QStringLiteral("O'Brien"), 20, false},
                       {"p3", QStringLiteral("O'Brien Jr"), 30, true},
                       {"p4", QStringLiteral("O'Brien-Smith"), 40, false},
                       {"p5", QString(), 50, true},
                       {"p6", QStringLiteral("obrien"), 5000000001, true}},
                      &seedError),
            qPrintable(seedError));
    Query query(db);
    const RegValues t(fixture.table());
    const QString tag = QStringLiteral("[%1] ").arg(engine);

    // a row with a NULL amount: the typed insert binds it
    const auto nullAmount = query.insert(t, t.k, t.label, t.amount)
                                .values(QStringLiteral("p7"), QStringLiteral("Ann"), sqlNull)
                                .execute();
    QVERIFY2(nullAmount.succeeded(), qPrintable(tag + nullAmount.error.text()));
    QCOMPARE(nullAmount.rowsAffected, 1);

    // The keys a predicate selects, in key order, after a query that ran; a failed one or a
    // different set is reported with what the engine said. Compared as text: a QStringList
    // comparison trips STL4043 on Qt 5.15 with the current MSVC STL
    QString problem;
    const auto selects = [&](OP::Clause clause, const QStringList& expected) {
        const QList<QVariantMap> rows = query.select(fixture.table(), {"k"})
                                      .where(std::move(clause))
                                      .orderBy(QStringLiteral("k"), Order::ASC)
                                      .execute().rows;
        const QString selected = resultKeys(rows).join(QStringLiteral(", "));
        const QString wanted = expected.join(QStringLiteral(", "));
        if (query.hasError() || selected != wanted)
            problem = tag + QStringLiteral("selected %1, expected %2: %3").arg(selected, wanted, query.lastError().text());
        return !query.hasError() && selected == wanted;
    };
    const QStringList all{QStringLiteral("p1"), QStringLiteral("p2"), QStringLiteral("p3"),
                          QStringLiteral("p4"), QStringLiteral("p5"), QStringLiteral("p6"),
                          QStringLiteral("p7")};

    // LIKE binds the pattern as given: the apostrophe in it is data on every engine, and the
    // wildcards are the caller's, none included. The case rule is the engine's own and is
    // not asserted
    QVERIFY2(selects(t.label.like("O'B%"), {QStringLiteral("p2"), QStringLiteral("p3"), QStringLiteral("p4")}),
             qPrintable(problem));
    QVERIFY2(selects(t.label.like("O'Brien"), {QStringLiteral("p2")}), qPrintable(problem));
    QVERIFY2(selects(t.label.like("O'Brien_%"), {QStringLiteral("p3"), QStringLiteral("p4")}), qPrintable(problem));
    QVERIFY2(selects(t.label.like("%-Sm_th"), {QStringLiteral("p4")}), qPrintable(problem));
    QVERIFY2(selects(t.label.like("Ann"), {QStringLiteral("p1"), QStringLiteral("p7")}), qPrintable(problem));
    // ...and a NULL pattern, like a NULL operand of any comparison, selects nothing
    QVERIFY2(selects(OP::LIKE(t.table["label"], nullString()), QStringList()), qPrintable(problem));

    // BETWEEN is inclusive at both bounds, with the column's type for each bound; a NULL
    // column value is in no range and outside none
    QVERIFY2(selects(t.amount.between(20, 40), {QStringLiteral("p2"), QStringLiteral("p3"), QStringLiteral("p4")}),
             qPrintable(problem));
    QVERIFY2(selects(t.amount.between(19, 41), {QStringLiteral("p2"), QStringLiteral("p3"), QStringLiteral("p4")}),
             qPrintable(problem));
    QVERIFY2(selects(!t.amount.between(20, 40), {QStringLiteral("p1"), QStringLiteral("p5"), QStringLiteral("p6")}),
             qPrintable(problem));
    QVERIFY2(selects(OP::BETWEEN(t.table["amount"], nullLongLong(), 40), QStringList()), qPrintable(problem));
    QVERIFY2(selects(t.amount.between(5000000000, 5000000002), {QStringLiteral("p6")}), qPrintable(problem));
    QVERIFY2(selects(t.amount.between(-5000000000, 5000000000),
                     {QStringLiteral("p1"), QStringLiteral("p2"), QStringLiteral("p3"), QStringLiteral("p4"),
                      QStringLiteral("p5")}), qPrintable(problem));

    // NOT IN is the negated IN, and an empty one is true for every row, a NULL too. A match
    // wins over a NULL in the list; without one, IN and NOT IN are both unknown, so a NULL in
    // the column or in the list selects nothing through either
    QVERIFY2(selects(t.k.notIn({"p2", QString("p3")}),
                     {QStringLiteral("p1"), QStringLiteral("p4"), QStringLiteral("p5"), QStringLiteral("p6"),
                      QStringLiteral("p7")}), qPrintable(problem));
    QVERIFY2(selects(t.k.in({"p2", "p3"}), {QStringLiteral("p2"), QStringLiteral("p3")}), qPrintable(problem));
    QVERIFY2(selects(t.k.notIn({}), all), qPrintable(problem));
    QVERIFY2(selects(t.k.notIn(QList<QString>()), all), qPrintable(problem));
    QVERIFY2(selects(t.k.in({}), QStringList()), qPrintable(problem));
    QVERIFY2(selects(OP::NOT_IN(t.table["k"], QVariantList{QStringLiteral("p1"), nullString()}), QStringList()),
             qPrintable(problem));
    QVERIFY2(selects(OP::IN(t.table["k"], QVariantList{QStringLiteral("p7"), nullString()}),
                     {QStringLiteral("p7")}), qPrintable(problem));

    // IS NOT NULL is the negated IS NULL
    QVERIFY2(selects(t.label.isNotNull(), {QStringLiteral("p1"), QStringLiteral("p2"), QStringLiteral("p3"),
                                           QStringLiteral("p4"), QStringLiteral("p6"), QStringLiteral("p7")}),
             qPrintable(problem));
    QVERIFY2(selects(t.label.isNull(), {QStringLiteral("p5")}), qPrintable(problem));

    // The four in one WHERE, each binding in its place, the pattern and the low bound being
    // of different types: each conjunct alone selects more than they do together
    QVERIFY2(selects(t.label.like("O'B%") && t.amount.between(25, 40)
                     && !t.k.notIn({"p1", "p3", "p4", "p5"}) && t.label.isNotNull(),
                     {QStringLiteral("p3"), QStringLiteral("p4")}), qPrintable(problem));
    QVERIFY2(selects(t.label.like("O'B%") && t.amount.between(25, 40), {QStringLiteral("p3"), QStringLiteral("p4")}),
             qPrintable(problem));

    // Through the writes: the clause selects what is deleted, SET binds before a WHERE of
    // two bounds, and what they left is what the predicates find
    const auto removed = query.deleteFrom(t).where(t.label.like("O'B%") && t.flag == false).execute();
    QVERIFY2(removed.succeeded(), qPrintable(tag + removed.error.text()));
    QCOMPARE(removed.rowsAffected, 2);
    QVERIFY2(selects(t.label.like("O'B%"), {QStringLiteral("p3")}), qPrintable(problem));
    const auto updated = query.update(t).set(t.flag, false).where(t.amount.between(30, 50)).execute();
    QVERIFY2(updated.succeeded(), qPrintable(tag + updated.error.text()));
    QCOMPARE(updated.rowsAffected, 2);
    QVERIFY2(selects(t.flag == false, {QStringLiteral("p3"), QStringLiteral("p5")}), qPrintable(problem));
    QVERIFY2(selects(t.amount.isNotNull() && !t.amount.between(0, 100), {QStringLiteral("p6")}),
             qPrintable(problem));
    QVERIFY2(selects(t.amount.between(-5000000000, 5000000000),
                     {QStringLiteral("p1"), QStringLiteral("p3"), QStringLiteral("p5")}), qPrintable(problem));
}

/***************************************************************************************/
// Grouping, ordering and DISTINCT (issue #46). Compilation only: no connection, no driver.

void RegressionTest::orderGroupCompilation()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    const RegValues t(QStringLiteral("reg"));
    const RegValues aliased(QStringLiteral("reg"), QStringLiteral("r"));
    const RegValues other(QStringLiteral("reg"), QStringLiteral("o"));
    QString why;

    // Each call appending its term, by declared and dynamic references and by a trusted expression,
    // with a WHERE and a HAVING whose bindings the terms leave in place
    auto select = Selector(aliased, {aliased.flag, RawSql("COUNT(*)").as("total")})
                      .where(aliased.label.like("O'B%") && aliased.amount.between(7, 7000000000))
                      .groupBy(aliased.flag)
                      .groupBy(aliased.table["k"])
                      .having(OP::GT(aliased.table["amount"], 1))
                      .orderBy(RawSql(QStringLiteral("total")), Order::DESC)
                      .orderBy(aliased.flag, Order::ASC);
    const QVariantList bindings{QStringLiteral("O'B%"), QVariant::fromValue(qlonglong{7}),
                                QVariant::fromValue(qlonglong{7000000000}), 1};
    const QString postgres = QStringLiteral(
        "SELECT \"r\".\"flag\", COUNT(*) AS \"total\" FROM \"reg\" AS \"r\" "
        "WHERE (\"r\".\"label\" LIKE ?) AND (\"r\".\"amount\" BETWEEN ? AND ?) "
        "GROUP BY \"r\".\"flag\", \"r\".\"k\" HAVING \"r\".\"amount\" > ? ORDER BY total DESC, \"r\".\"flag\" ASC;");
    QVERIFY2(matchesStatement(select.build(), postgres, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::PostgreSQL), postgres, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"r\".\"flag\", COUNT(*) AS \"total\" FROM \"reg\" AS \"r\" "
        "WHERE (`r`.`label` LIKE ?) AND (`r`.`amount` BETWEEN ? AND ?) "
        "GROUP BY \"r\".\"flag\", \"r\".\"k\" HAVING `r`.`amount` > ? ORDER BY total DESC, \"r\".\"flag\" ASC;"),
                              bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [r].[flag], COUNT(*) AS [total] FROM [reg] AS [r] "
        "WHERE ([r].[label] LIKE ?) AND ([r].[amount] BETWEEN ? AND ?) "
        "GROUP BY [r].[flag], [r].[k] HAVING [r].[amount] > ? ORDER BY total DESC, [r].[flag] ASC;"),
                              bindings, &why), qPrintable(why));

    // The exact-order check means what it says here too: the pattern where the HAVING value
    // goes is caught, and so is a binding the terms would add
    auto swapped = bindings;
    std::swap(swapped[0], swapped[3]);
    QVERIFY2(!matchesStatement(select.build(), postgres, swapped, &why),
             qPrintable(QStringLiteral("a WHERE binding swapped with the HAVING one was accepted: %1").arg(why)));
    auto extra = bindings;
    extra.append(0);
    QVERIFY2(!matchesStatement(select.build(), postgres, extra, &why),
             qPrintable(QStringLiteral("a fifth binding was accepted: %1").arg(why)));

    // DISTINCT, a second call changing nothing; two aliases of one table, each by its own
    // references; and the SQL Server page after the terms, binding the page's values alone
    QVERIFY2(matchesStatement(Selector(aliased, {aliased.k}).distinct().distinct().orderBy(aliased.k, Order::ASC)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT DISTINCT [r].[k] FROM [reg] AS [r] ORDER BY [r].[k] ASC;"),
                              {}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector(aliased, {aliased.k, other.label})
                                  .join(other, other.id == aliased.id)
                                  .groupBy(other.label)
                                  .orderBy(other.label, Order::DESC)
                                  .orderBy(aliased.k, Order::ASC)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT [r].[k], [o].[label] FROM [reg] AS [r] "
                                             "INNER JOIN [reg] AS [o] ON [o].[id] = [r].[id] "
                                             "GROUP BY [o].[label] ORDER BY [o].[label] DESC, [r].[k] ASC;"),
                              {}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector(t, {t.k})
                                  .orderBy(t.amount, Order::ASC)
                                  .orderBy(QStringLiteral("k"), Order::DESC)
                                  .offset(3)
                                  .limit(4)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[k] FROM [reg] ORDER BY [reg].[amount] ASC, [reg].[k] DESC "
                                             "OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;"),
                              QVariantList{3, 4}, &why), qPrintable(why));

    // What the build refuses on every dialect
    const auto refusal = [](const CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<CompileError>(&result);
        return error && error->message.contains(expected);
    };
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
    {
        QVERIFY2(refusal(Selector(t, {t.k}).orderBy(t.k, Order::ASC).orderBy("", Order::DESC).build(dialect),
                         QStringLiteral("identifier")),
                 "a blank sort name after a good one compiled");
        QVERIFY2(refusal(Selector(t, {t.k}).orderBy(t.k, Order::ASC).orderBy(RawSql(" "), Order::DESC).build(dialect),
                         QStringLiteral("RawSql")),
                 "a blank sort expression after a good one compiled");
        QVERIFY2(refusal(Selector(t, {t.k}).groupBy(t.flag).groupBy(" ").build(dialect),
                         QStringLiteral("identifier")),
                 "a blank group name after a good one compiled");
        QVERIFY2(refusal(Selector(t, {t.k}).groupBy(t.flag).groupBy(RawSql(" ")).build(dialect),
                         QStringLiteral("RawSql")),
                 "a blank group expression after a good one compiled");
    }
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::string_names_roundtrip_data()
{
    addEngineRows();
}

// Step 4 of #27: a string given to orderBy() or groupBy() is the name of a column, whatever it
// reads like, and every engine takes it for that name: sorted by the column, the rows come in
// another order than the SQL the name spells would give them
void RegressionTest::string_names_roundtrip()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    const bool sqlServer = engine == QStringLiteral("sqlserver");
    // Temporary on every engine, #temporary on SQL Server
    const QString table = sqlServer ? QStringLiteral("#qsqlb_odd_names") : QStringLiteral("qsqlb_odd_names");
    const auto quoted = [&](QString part) {
        if (sqlServer)
            return QLatin1Char('[') + part.replace(QLatin1Char(']'), QStringLiteral("]]")) + QLatin1Char(']');
        return QLatin1Char('"') + part.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
    };
    // Columns named as SQL reads them: a function call, a sort of its own, an aggregate, a quote
    const QStringList odd{QStringLiteral("LOWER(n)"), QStringLiteral("n DESC"), QStringLiteral("COUNT(*)"),
                          QStringLiteral("na\"me")};
    const QString textType = sqlServer ? QStringLiteral("nvarchar(64)") : QStringLiteral("TEXT");
    QStringList definition{QStringLiteral("n INTEGER NOT NULL")};
    for (const QString& name : odd)
        definition.append(quoted(name) + QLatin1Char(' ') + textType + QStringLiteral(" NOT NULL"));
    const QString ddl = (sqlServer ? QStringLiteral("CREATE TABLE ") : QStringLiteral("CREATE TEMP TABLE "))
        + quoted(table) + QStringLiteral(" (") + definition.join(QStringLiteral(", ")) + QStringLiteral(")");
    QVERIFY2(query.executeSql(ddl).isActive(), qPrintable(query.lastError().text()));

    // The rows go in through the library, which quotes the same names on their way in
    const QStringList names = QStringList{QStringLiteral("n")} + odd;
    const auto written = query.insert(table, names)
                             .values({1, QStringLiteral("w"), QStringLiteral("a"), QStringLiteral("k"), QStringLiteral("p")})
                             .values({2, QStringLiteral("b"), QStringLiteral("z"), QStringLiteral("b"), QStringLiteral("q")})
                             .values({3, QStringLiteral("k"), QStringLiteral("m"), QStringLiteral("k"), QStringLiteral("r")})
                             .execute();
    QVERIFY2(written.succeeded(), qPrintable(written.error.text()));

    QString problem;
    // The ids in the order they come back; a failed query or another order is reported with
    // what the engine said
    const auto ids = [&](Selector selector, const QString& expected) {
        const QList<QVariantMap> stored = std::move(selector).execute().rows;
        QStringList got;
        for (const QVariantMap& fields : stored)
            got.append(fields.value(QStringLiteral("n")).toString());
        const QString shown = got.join(QLatin1Char(','));
        if (query.hasError() || shown != expected)
            problem = QStringLiteral("[%1] got %2, expected %3: %4").arg(engine, shown, expected, query.lastError().text());
        return !query.hasError() && shown == expected;
    };
    // LOWER(n) over the integers is 1, 2, 3 on every engine, where the column reads w, b, k;
    // n DESC as SQL is 3, 2, 1, where the column reads a, z, m
    QVERIFY2(ids(query.select(table, {QStringLiteral("n")}).orderBy(QStringLiteral("LOWER(n)"), Order::ASC),
                 QStringLiteral("2,3,1")),
             qPrintable(problem));
    QVERIFY2(ids(query.select(table, {QStringLiteral("n")}).orderBy(QStringLiteral("n DESC"), Order::ASC),
                 QStringLiteral("1,3,2")),
             qPrintable(problem));
    // A name with a quote in it decides the ties of the first term, each way round
    QVERIFY2(ids(query.select(table, {QStringLiteral("n")})
                     .orderBy(QStringLiteral("COUNT(*)"), Order::ASC)
                     .orderBy(QStringLiteral("na\"me"), Order::DESC),
                 QStringLiteral("2,3,1")),
             qPrintable(problem));
    QVERIFY2(ids(query.select(table, {QStringLiteral("n")})
                     .orderBy(QStringLiteral("COUNT(*)"), Order::ASC)
                     .orderBy(QStringLiteral("na\"me"), Order::ASC),
                 QStringLiteral("2,1,3")),
             qPrintable(problem));

    // Grouped by the column called COUNT(*): two groups, of one row and of two. Grouped by the
    // count itself, the names would not come out that way
    const TableRef oddTable(table);
    const auto grouped = query.select(oddTable, {oddTable["COUNT(*)"].as(QStringLiteral("kind")),
                                                  RawSql(QStringLiteral("COUNT(*)")).as(QStringLiteral("per_group"))})
                             .groupBy(QStringLiteral("COUNT(*)"))
                             .orderBy(QStringLiteral("COUNT(*)"), Order::ASC)
                             .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QStringList counted;
    for (const QVariantMap& fields : grouped)
        counted.append(fields.value(QStringLiteral("kind")).toString() + QLatin1Char('=')
                       + QString::number(fields.value(QStringLiteral("per_group")).toInt()));
    QCOMPARE(counted.join(QLatin1Char(';')), QStringLiteral("b=1;k=2"));
}

void RegressionTest::order_group_distinct_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::order_group_distinct_roundtrip()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    QString seedError;
    // labels and flags with duplicates, one label a NULL, and amounts that order the
    // duplicates differently within each label
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"d1", QStringLiteral("Ann"), 10, true},
                       {"d2", QStringLiteral("Ann"), 20, false},
                       {"d3", QStringLiteral("Bob"), 30, true},
                       {"d4", QStringLiteral("Ann"), 40, false},
                       {"d5", QString(), 50, true},
                       {"d6", QStringLiteral("Bob"), 60, true}},
                      &seedError),
            qPrintable(seedError));
    Query query(db);
    const RegValues t(fixture.table());
    const RegValues other(fixture.table(), QStringLiteral("o"));
    const QString tag = QStringLiteral("[%1] ").arg(engine);

    // Each row as the named cells joined by |, the rows by "; ", in the order they come back,
    // after a query that ran; a failed one or a different list is reported with what the engine
    // said. A NULL is spelled out and a flag shown as 1 or 0, whatever type the engine hands
    // back. Compared as text: a QStringList comparison trips STL4043 on Qt 5.15 with the
    // current MSVC STL
    QString problem;
    const auto rows = [&](Selector selector, std::initializer_list<QString> keys, const QString& expected) {
        const QList<QVariantMap> stored = std::move(selector).execute().rows;
        QStringList got;
        for (const QVariantMap& fields : stored)
        {
            QStringList cells;
            for (const QString& key : keys)
            {
                const QVariant value = fields.value(key);
                cells.append(value.isNull() ? QStringLiteral("NULL")
                                            : key == QStringLiteral("flag") ? QString::number(value.toBool())
                                                                            : value.toString());
            }
            got.append(cells.join(QLatin1Char('|')));
        }
        const QString shown = got.join(QStringLiteral("; "));
        if (query.hasError() || shown != expected)
            problem = tag + QStringLiteral("got %1, expected %2: %3").arg(shown, expected, query.lastError().text());
        return !query.hasError() && shown == expected;
    };

    // Sorting with tied primary keys: the label alone leaves its duplicates in any order; the
    // second term decides it, a reference or a name alike, and a page comes out of it
    QVERIFY2(rows(query.select(t, {t.k, t.label, t.amount}).where(t.label.isNotNull())
                      .orderBy(t.label, Order::ASC)
                      .orderBy(t.amount, Order::DESC),
                  {QStringLiteral("k")}, QStringLiteral("d4; d2; d1; d6; d3")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.k, t.label}).where(t.label.isNotNull())
                      .orderBy(t.label, Order::ASC)
                      .orderBy(QStringLiteral("amount"), Order::DESC),
                  {QStringLiteral("k")}, QStringLiteral("d4; d2; d1; d6; d3")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.k, t.label}).where(t.label.isNotNull())
                      .orderBy(t.label, Order::ASC)
                      .orderBy(t.amount, Order::ASC)
                      .limit(2)
                      .offset(1),
                  {QStringLiteral("k")}, QStringLiteral("d2; d4")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.k}).orderBy(t.k, Order::ASC).offset(3).limit(2), {QStringLiteral("k")},
                  QStringLiteral("d4; d5")), qPrintable(problem));

    // Grouping by references: one row per group, counted, in the order asked for; HAVING over
    // a grouped column; and two aliases of one table, every row grouped with a partner
    QVERIFY2(rows(query.select(t, {t.flag, RawSql("COUNT(*)").as("total")}).groupBy(t.flag).orderBy(t.flag, Order::DESC),
                  {QStringLiteral("flag"), QStringLiteral("total")}, QStringLiteral("1|4; 0|2")),
             qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.label, t.flag, RawSql("COUNT(*)").as("total")}).where(t.label.isNotNull())
                      .groupBy(t.label)
                      .groupBy(t.flag)
                      .orderBy(t.label, Order::ASC)
                      .orderBy(t.flag, Order::DESC),
                  {QStringLiteral("label"), QStringLiteral("flag"), QStringLiteral("total")},
                  QStringLiteral("Ann|1|1; Ann|0|2; Bob|1|2")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.label}).groupBy(t.label).having(t.label == QStringLiteral("Bob")),
                  {QStringLiteral("label")}, QStringLiteral("Bob")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.k})
                      .join(other, other.flag == t.flag && other.id != t.id)
                      .groupBy(t.k)
                      .orderBy(t.k, Order::ASC),
                  {QStringLiteral("k")}, QStringLiteral("d1; d2; d3; d4; d5; d6")), qPrintable(problem));

    // DISTINCT over duplicated inputs: one row per distinct value, and a second call changes nothing
    QVERIFY2(rows(query.select(t, {t.flag}).distinct().orderBy(t.flag, Order::DESC), {QStringLiteral("flag")},
                  QStringLiteral("1; 0")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.label}).distinct().distinct().where(t.label.isNotNull()).orderBy(t.label, Order::ASC),
                  {QStringLiteral("label")}, QStringLiteral("Ann; Bob")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.label, t.flag}).distinct().where(t.label.isNotNull())
                      .orderBy(t.label, Order::ASC)
                      .orderBy(t.flag, Order::DESC),
                  {QStringLiteral("label"), QStringLiteral("flag")}, QStringLiteral("Ann|1; Ann|0; Bob|1")),
             qPrintable(problem));
    // ...the NULL once among them, wherever the engine sorts it
    const QList<QVariantMap> labels = query.select(t, {t.label}).distinct().orderBy(t.label, Order::ASC).execute().rows;
    QSet<QString> distinct;
    for (const QVariantMap& row : labels)
    {
        const QVariant label = row.value(QStringLiteral("label"));
        distinct.insert(label.isNull() ? QStringLiteral("<NULL>") : label.toString());
    }
    QVERIFY2(!query.hasError() && labels.size() == 3 && distinct.contains(QStringLiteral("<NULL>"))
                 && distinct.contains(QStringLiteral("Ann")) && distinct.contains(QStringLiteral("Bob")),
             qPrintable(tag + query.lastError().text()));
}

/***************************************************************************************/
// The aggregates (issue #47). Compilation only: no connection, no driver.

void RegressionTest::aggregateCompilation()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    const RegValues t(QStringLiteral("reg"));
    const RegValues aliased(QStringLiteral("reg"), QStringLiteral("r"));
    const RegValues other(QStringLiteral("reg"), QStringLiteral("o"));
    QString why;

    // The example of the issue on the fixture table: COUNT(*) and the functions over declared
    // columns, a composed having(), an aggregate as an ORDER BY term beside a trusted expression; the
    // bindings of WHERE, then of having(), and none from an aggregate
    auto select = Selector(aliased, {aliased.flag, COUNT().as("rows"), COUNT(aliased.amount).as("paid"),
                                     COUNT_DISTINCT(aliased.amount).as("levels"), SUM(aliased.amount).as("total"),
                                     AVG(aliased.amount).as("mean"), MIN(aliased.amount).as("low"),
                                     MAX(aliased.amount).as("high")})
                      .where(aliased.label.like("O'B%") && aliased.amount.between(1, 1000))
                      .groupBy(aliased.flag)
                      .having(COUNT() >= 2 && AVG(aliased.amount) > 150 || !(MIN(aliased.amount) == 7))
                      .orderBy(AVG(aliased.amount), Order::DESC)
                      .orderBy(RawSql(QStringLiteral("total")), Order::ASC);
    const QVariantList bindings{QStringLiteral("O'B%"), QVariant::fromValue(qlonglong{1}),
                                QVariant::fromValue(qlonglong{1000}), 2, 150, 7};
    const QString postgres = QStringLiteral(
        "SELECT \"r\".\"flag\", COUNT(*) AS \"rows\", COUNT(\"r\".\"amount\") AS \"paid\", "
        "COUNT(DISTINCT \"r\".\"amount\") AS \"levels\", SUM(\"r\".\"amount\") AS \"total\", "
        "AVG(\"r\".\"amount\") AS \"mean\", MIN(\"r\".\"amount\") AS \"low\", MAX(\"r\".\"amount\") AS \"high\" "
        "FROM \"reg\" AS \"r\" WHERE (\"r\".\"label\" LIKE ?) AND (\"r\".\"amount\" BETWEEN ? AND ?) "
        "GROUP BY \"r\".\"flag\" HAVING ((COUNT(*) >= ?) AND (AVG(\"r\".\"amount\") > ?)) OR (NOT (MIN(\"r\".\"amount\") = ?)) "
        "ORDER BY AVG(\"r\".\"amount\") DESC, total ASC;");
    QVERIFY2(matchesStatement(select.build(), postgres, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::PostgreSQL), postgres, bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SQLite), QStringLiteral(
        "SELECT \"r\".\"flag\", COUNT(*) AS \"rows\", COUNT(\"r\".\"amount\") AS \"paid\", "
        "COUNT(DISTINCT \"r\".\"amount\") AS \"levels\", SUM(\"r\".\"amount\") AS \"total\", "
        "AVG(\"r\".\"amount\") AS \"mean\", MIN(\"r\".\"amount\") AS \"low\", MAX(\"r\".\"amount\") AS \"high\" "
        "FROM \"reg\" AS \"r\" WHERE (`r`.`label` LIKE ?) AND (`r`.`amount` BETWEEN ? AND ?) "
        "GROUP BY \"r\".\"flag\" HAVING ((COUNT(*) >= ?) AND (AVG(`r`.`amount`) > ?)) OR (NOT (MIN(`r`.`amount`) = ?)) "
        "ORDER BY AVG(\"r\".\"amount\") DESC, total ASC;"),
                              bindings, &why), qPrintable(why));
    QVERIFY2(matchesStatement(select.build(Dialect::SqlServer), QStringLiteral(
        "SELECT [r].[flag], COUNT(*) AS [rows], COUNT([r].[amount]) AS [paid], "
        "COUNT(DISTINCT [r].[amount]) AS [levels], SUM([r].[amount]) AS [total], AVG([r].[amount]) AS [mean], "
        "MIN([r].[amount]) AS [low], MAX([r].[amount]) AS [high] "
        "FROM [reg] AS [r] WHERE ([r].[label] LIKE ?) AND ([r].[amount] BETWEEN ? AND ?) "
        "GROUP BY [r].[flag] HAVING ((COUNT(*) >= ?) AND (AVG([r].[amount]) > ?)) OR (NOT (MIN([r].[amount]) = ?)) "
        "ORDER BY AVG([r].[amount]) DESC, total ASC;"),
                              bindings, &why), qPrintable(why));

    // The exact-order check means what it says here too: the two having() values swapped, or
    // one of them dropped, is caught
    auto swapped = bindings;
    std::swap(swapped[3], swapped[4]);
    QVERIFY2(!matchesStatement(select.build(), postgres, swapped, &why),
             qPrintable(QStringLiteral("the having() values swapped were accepted: %1").arg(why)));
    auto dropped = bindings;
    dropped.removeLast();
    QVERIFY2(!matchesStatement(select.build(), postgres, dropped, &why),
             qPrintable(QStringLiteral("a having() binding dropped was accepted: %1").arg(why)));

    // Each comparison with its bound value on the right
    QVERIFY2(matchesStatement(Selector(t, {t.k}).groupBy(t.flag)
                                  .having(COUNT(t.amount) == 1 && MIN(t.amount) < 2 && MAX(t.amount) > 3)
                                  .build(),
                              QStringLiteral("SELECT \"reg\".\"k\" FROM \"reg\" GROUP BY \"reg\".\"flag\" "
                                             "HAVING ((COUNT(\"reg\".\"amount\") = ?) AND (MIN(\"reg\".\"amount\") < ?)) "
                                             "AND (MAX(\"reg\".\"amount\") > ?);"),
                              QVariantList{1, 2, 3}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector(t, {t.k}).groupBy(t.flag)
                                  .having(COUNT(t.amount) != 1 || (MIN(t.amount) <= 2 && MAX(t.amount) >= 3))
                                  .build(),
                              QStringLiteral("SELECT \"reg\".\"k\" FROM \"reg\" GROUP BY \"reg\".\"flag\" "
                                             "HAVING (COUNT(\"reg\".\"amount\") != ?) OR ((MIN(\"reg\".\"amount\") <= ?) "
                                             "AND (MAX(\"reg\".\"amount\") >= ?));"),
                              QVariantList{1, 2, 3}, &why), qPrintable(why));

    // A bare reference qualified in a projection and bare in a predicate, with a quoted component;
    // COUNT(DISTINCT) beside SELECT DISTINCT; two aliases of one table; and the SQL Server page
    // after an aggregate term
    QVERIFY2(matchesStatement(Selector(aliased, {SUM(ColumnRef("am\"ount")).as("pay"), aliased.k})
                                  .groupBy(ColumnRef("flag"))
                                  .having(AVG(ColumnRef("amount")) >= 5)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT SUM([r].[am\"ount]) AS [pay], [r].[k] FROM [reg] AS [r] "
                                             "GROUP BY [r].[flag] HAVING AVG([amount]) >= ?;"),
                              QVariantList{5}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector(t, {t.flag, COUNT_DISTINCT(t.amount).as("n")}).distinct().groupBy(t.flag).build(),
                              QStringLiteral("SELECT DISTINCT \"reg\".\"flag\", COUNT(DISTINCT \"reg\".\"amount\") AS \"n\" "
                                             "FROM \"reg\" GROUP BY \"reg\".\"flag\";"),
                              {}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector(t, {t.k, other.label})
                                  .join(other, other.flag == t.flag && other.id != t.id)
                                  .groupBy(other.label)
                                  .having(COUNT(other.amount) > 1)
                                  .orderBy(AVG(other.amount), Order::ASC)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[k], [o].[label] FROM [reg] "
                                             "INNER JOIN [reg] AS [o] ON ([o].[flag] = [reg].[flag]) AND ([o].[id] != [reg].[id]) "
                                             "GROUP BY [o].[label] HAVING COUNT([o].[amount]) > ? ORDER BY AVG([o].[amount]) ASC;"),
                              QVariantList{1}, &why), qPrintable(why));
    QVERIFY2(matchesStatement(Selector(t, {t.flag}).groupBy(t.flag).orderBy(COUNT(), Order::ASC).offset(3).limit(4)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[flag] FROM [reg] GROUP BY [reg].[flag] "
                                             "ORDER BY COUNT(*) ASC OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;"),
                              QVariantList{3, 4}, &why), qPrintable(why));

    // What the build refuses: two aggregates under one output alias; and an aggregate predicate
    // outside having(), on every dialect, nested under AND, OR and NOT alike
    const auto refusal = [](const CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<CompileError>(&result);
        return error && error->message.contains(expected);
    };
    QVERIFY2(refusal(Selector(t, {COUNT().as("n"), COUNT(t.amount).as("n")}).build(),
                     QStringLiteral("Duplicate SELECT result name: n")),
             "two aggregates under one output alias compiled");
    for (Dialect dialect : {Dialect::PostgreSQL, Dialect::SQLite, Dialect::SqlServer})
    {
        QVERIFY2(refusal(Selector(t, {t.k}).where(COUNT() > 1).build(dialect),
                         QStringLiteral("the WHERE predicate takes none")),
                 "an aggregate in WHERE compiled");
        QVERIFY2(refusal(Selector(t, {t.k}).where(t.flag == true && (COUNT() > 1 || !(AVG(t.amount) <= 2))).build(dialect),
                         QStringLiteral("the WHERE predicate takes none")),
                 "a nested aggregate in WHERE compiled");
        QVERIFY2(refusal(Selector(t, {t.k}).join(other, other.flag == t.flag && MAX(other.amount) > 1).build(dialect),
                         QStringLiteral("a JOIN ON predicate takes none")),
                 "an aggregate in an ON predicate compiled");
        QVERIFY2(refusal(Updater(t).set(t.label, "x").where(t.k == "m1" && COUNT() > 1).build(dialect),
                         QStringLiteral("an UPDATE takes none")),
                 "an aggregate in the WHERE of an UPDATE compiled");
        QVERIFY2(refusal(Deleter(t).where(COUNT() > 1).build(dialect), QStringLiteral("a DELETE takes none")),
                 "an aggregate in the WHERE of a DELETE compiled");
    }
    // ...where having() takes the same clause, and trusted SQL is not parsed
    QVERIFY(std::holds_alternative<CompiledQuery>(Selector(t, {t.k}).groupBy(t.flag).having(COUNT() > 1).build()));
    QVERIFY(std::holds_alternative<CompiledQuery>(
        Selector(t, {t.k}).where(OP::Clause::trustedSql(QStringLiteral("COUNT(*) > 1"))).build()));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void RegressionTest::aggregate_roundtrip_data()
{
    addEngineRows();
}

void RegressionTest::aggregate_roundtrip()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    QString seedError;
    // two flags, three rows in each, two of them paid, and the two paid amounts equal in one
    // flag: the NULLs tell COUNT(*) from COUNT(column), the duplicate COUNT(column) from
    // COUNT(DISTINCT column)
    QVERIFY2(seedRows(db, fixture.table(), engine,
                      {{"a1", QStringLiteral("x"), 100, true},
                       {"a3", QStringLiteral("x"), 100, true},
                       {"a4", QStringLiteral("x"), 300, false},
                       {"a5", QStringLiteral("x"), 200, false}},
                      &seedError),
            qPrintable(seedError));
    Query query(db);
    const RegValues t(fixture.table());
    const QString tag = QStringLiteral("[%1] ").arg(engine);
    const auto nullAmounts = query.insert(t, t.k, t.label, t.amount, t.flag)
                                 .values(QStringLiteral("a2"), QStringLiteral("x"), sqlNull, true)
                                 .values(QStringLiteral("a6"), QStringLiteral("x"), sqlNull, false)
                                 .execute();
    QVERIFY2(nullAmounts.succeeded(), qPrintable(tag + nullAmounts.error.text()));
    QCOMPARE(nullAmounts.rowsAffected, 2);

    // Each row as the named cells joined by |, the rows by "; ", in the order they come back,
    // after a query that ran. A NULL is spelled out, a flag shown as 1 or 0 and a mean as a
    // number, whatever type the engine hands back. Compared as text: a QStringList comparison
    // trips STL4043 on Qt 5.15 with the current MSVC STL
    QString problem;
    const auto rows = [&](Selector selector, const QStringList& keys, const QString& expected) {
        const QList<QVariantMap> stored = std::move(selector).execute().rows;
        QStringList got;
        for (const QVariantMap& fields : stored)
        {
            QStringList cells;
            for (const QString& key : keys)
            {
                const QVariant value = fields.value(key);
                cells.append(value.isNull() ? QStringLiteral("NULL")
                                            : key == QStringLiteral("flag") ? QString::number(value.toBool())
                                            : key == QStringLiteral("mean") ? QString::number(value.toDouble())
                                                                            : value.toString());
            }
            got.append(cells.join(QLatin1Char('|')));
        }
        const QString shown = got.join(QStringLiteral("; "));
        if (query.hasError() || shown != expected)
            problem = tag + QStringLiteral("got %1, expected %2: %3").arg(shown, expected, query.lastError().text());
        return !query.hasError() && shown == expected;
    };
    const auto groups = [&] {
        return query.select(t, {t.flag, COUNT().as("rows"), COUNT(t.amount).as("paid"), COUNT_DISTINCT(t.amount).as("levels"),
                                SUM(t.amount).as("total"), AVG(t.amount).as("mean"), MIN(t.amount).as("low"), MAX(t.amount).as("high")})
            .groupBy(t.flag);
    };
    const QStringList cells{QStringLiteral("flag"), QStringLiteral("rows"), QStringLiteral("paid"), QStringLiteral("levels"),
                            QStringLiteral("total"), QStringLiteral("mean"), QStringLiteral("low"), QStringLiteral("high")};
    const QString unpaid = QStringLiteral("0|3|2|2|500|250|200|300");
    const QString paid = QStringLiteral("1|3|2|1|200|100|100|100");

    // The seven functions over the groups: COUNT(*) the rows, COUNT(column) the non-NULL values,
    // COUNT(DISTINCT column) the distinct ones, the rest over the non-NULL ones
    QVERIFY2(rows(groups().orderBy(t.flag, Order::ASC), cells, unpaid + QStringLiteral("; ") + paid),
             qPrintable(problem));
    // having() filters the groups: composed, negated, and against the aggregates' own values
    QVERIFY2(rows(query.select(t, {t.flag}).groupBy(t.flag)
                      .having(COUNT() >= 3 && AVG(t.amount) > 150 || !(MIN(t.amount) == 100))
                      .orderBy(t.flag, Order::ASC),
                  {QStringLiteral("flag")}, QStringLiteral("0")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.flag}).groupBy(t.flag).having(AVG(t.amount) < 150).orderBy(t.flag, Order::ASC),
                  {QStringLiteral("flag")}, QStringLiteral("1")), qPrintable(problem));
    // WHERE filters the rows before the grouping, and an aggregate as an ORDER BY term orders
    // the groups, either way round
    QVERIFY2(rows(query.select(t, {t.flag}).where(t.amount.isNotNull()).groupBy(t.flag).having(COUNT() >= 2)
                      .orderBy(t.flag, Order::ASC),
                  {QStringLiteral("flag")}, QStringLiteral("0; 1")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.flag}).groupBy(t.flag).orderBy(AVG(t.amount), Order::DESC),
                  {QStringLiteral("flag")}, QStringLiteral("0; 1")), qPrintable(problem));
    QVERIFY2(rows(query.select(t, {t.flag}).groupBy(t.flag).orderBy(AVG(t.amount), Order::ASC),
                  {QStringLiteral("flag")}, QStringLiteral("1; 0")), qPrintable(problem));

    // An aggregate predicate is for having(): a WHERE refuses it at build time, and a refused
    // UPDATE or DELETE leaves the data as it was
    const auto intact = [&] {
        const QList<QVariantMap> stored = query.select(t, {COUNT().as("rows"), SUM(t.amount).as("total")}).execute().rows;
        return !query.hasError() && stored.size() == 1
            && stored.first().value(QStringLiteral("rows")).toLongLong() == 6
            && stored.first().value(QStringLiteral("total")).toLongLong() == 700;
    };
    QVERIFY2(intact(), qPrintable(tag + query.lastError().text()));
    QVERIFY(query.select(t, {t.k}).where(COUNT() > 1).execute().rows.isEmpty());
    QVERIFY2(query.hasError() && query.lastError().databaseText().contains(QStringLiteral("having()")),
             qPrintable(tag + query.lastError().text()));
    QSqlBuilder::ExecutionResult refusal{ExecutionResult::Status::Success, QSqlError(), -1};
    QVERIFY2(refusedWrite(query.update(t).set(t.amount, 0).where(COUNT() > 1), QStringLiteral("an UPDATE"), &refusal),
             qPrintable(tag + refusal.error.text()));
    QVERIFY2(refusedWrite(query.deleteFrom(t).where(t.k == QStringLiteral("a1") || MAX(t.amount) > 0),
                          QStringLiteral("a DELETE"), &refusal),
             qPrintable(tag + refusal.error.text()));
    QVERIFY2(intact(), qPrintable(tag + query.lastError().text()));
    // ...and the same aggregate in having() runs
    QVERIFY2(rows(query.select(t, {t.flag}).groupBy(t.flag).having(COUNT() > 2).orderBy(t.flag, Order::ASC),
                  {QStringLiteral("flag")}, QStringLiteral("0; 1")), qPrintable(problem));
}

/***************************************************************************************/
// Raw SQL with bound values (issue #37), on every configured engine.

void RegressionTest::raw_bindings_data()
{
    addEngineRows();
}

void RegressionTest::raw_bindings()
{
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    const QString table = fixture.table();
    const QString tag = QStringLiteral("[%1] ").arg(engine);
    const bool wholeSecondTimes = engine == QStringLiteral("sqlserver");
    const bool utcWallClock = engine == QStringLiteral("postgresql");
    QString why;

    // Three rows through the same bound INSERT: a text with quotes, a backslash and Unicode,
    // a blob with NUL bytes, and the typed NULLs of a text and a blob column
    const QVector<QVariantList> rows{
        {QStringLiteral("b1"), QStringLiteral("O'Brien \"quoted\" \\ \u0416"), QByteArray::fromHex("004100ff00"),
         QVariant::fromValue(qlonglong{10})},
        {QStringLiteral("b2"), nullString(), nullByteArray(), QVariant::fromValue(qlonglong{20})},
        {QStringLiteral("b3"), QStringLiteral("\u041F\u0440\u0438\u0432\u0435\u0442"), QByteArray::fromHex("ff00ee00"),
         QVariant::fromValue(qlonglong{30})},
    };
    const QString insert = QStringLiteral("INSERT INTO %1 (k, label, payload, amount) VALUES (?, ?, ?, ?)").arg(table);
    for (const QVariantList& row : rows)
        QVERIFY2(query.executeSql(insert, row).isActive(), qPrintable(tag + query.lastError().text()));

    // A parameterized CTE: one input inside it and one after it, bound in that order. The
    // window is open at both ends, so only the middle row is in it...
    const QString cte = QStringLiteral(
        "WITH recent AS (SELECT id, k, label, payload, amount FROM %1 WHERE amount > ?) "
        "SELECT id, k, label, payload, amount FROM recent WHERE amount < ? ORDER BY id").arg(table);
    const auto window = [&](qlonglong low, qlonglong high) {
        return query.executeSql(cte, {QVariant::fromValue(low), QVariant::fromValue(high)});
    };
    QSqlQuery inside = window(10, 30);
    QVERIFY2(inside.isActive(), qPrintable(tag + query.lastError().text()));
    QVERIFY(inside.next());
    QCOMPARE(inside.value(1).toString(), QStringLiteral("b2"));
    QVERIFY(inside.value(2).isNull());
    QVERIFY(inside.value(3).isNull());
    QCOMPARE(inside.value(4).toLongLong(), qlonglong{20});
    QVERIFY(!inside.next());

    // ...and the same two inputs swapped find nothing: their order decides
    QSqlQuery swapped = window(30, 10);
    QVERIFY2(swapped.isActive(), qPrintable(tag + query.lastError().text()));
    QVERIFY2(!swapped.next(), qPrintable(tag + "the swapped inputs gave a row: a placeholder took the value of another"));

    // what was bound is what is stored, value for value
    QSqlQuery stored = query.executeSql(QStringLiteral(
        "SELECT k, label, payload, amount, CASE WHEN label IS NULL THEN 1 ELSE 0 END, "
        "CASE WHEN payload IS NULL THEN 1 ELSE 0 END, CASE WHEN amount IS NULL THEN 1 ELSE 0 END "
        "FROM %1 ORDER BY id").arg(table), {});
    QVERIFY2(stored.isActive(), qPrintable(tag + query.lastError().text()));
    for (const QVariantList& row : rows)
    {
        QVERIFY2(stored.next(), qPrintable(tag + QStringLiteral("the row %1 is missing").arg(row.first().toString())));
        QCOMPARE(stored.value(0).toString(), row.at(0).toString());
        QVERIFY2(roundTripValueEquals(QStringLiteral("label"), row.at(1), stored.value(1),
                                      storedFlag(stored, 4), wholeSecondTimes, utcWallClock, &why),
                 qPrintable(tag + why));
        QVERIFY2(roundTripValueEquals(QStringLiteral("payload"), row.at(2), stored.value(2),
                                      storedFlag(stored, 5), wholeSecondTimes, utcWallClock, &why),
                 qPrintable(tag + why));
        QVERIFY2(roundTripValueEquals(QStringLiteral("amount"), row.at(3), stored.value(3),
                                      storedFlag(stored, 6), wholeSecondTimes, utcWallClock, &why),
                 qPrintable(tag + why));
    }
    QVERIFY(!stored.next());
}

void RegressionTest::raw_bindings_transaction_data()
{
    addEngineRows();
}

void RegressionTest::raw_bindings_transaction()
{
    using namespace QSqlBuilder;
    QFETCH(QString, engine);

    EngineFixture fixture(engine, m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    const QString table = fixture.table();
    const QString tag = QStringLiteral("[%1] ").arg(engine);
    const QString insert = QStringLiteral("INSERT INTO %1 (k, label) VALUES (?, ?)").arg(table);
    const QString badInsert = QStringLiteral("INSERT INTO %1 (k, no_such_column) VALUES (?, ?)").arg(table);

    // The keys in the table, read by a query of the test's own. A read that fails is no
    // empty table: execution and fetching are checked before the keys are compared.
    const auto verifyKeys = [&db, &table, &tag](const QStringList& expected) {
        QSqlQuery select(db);
        QVERIFY2(select.exec(QStringLiteral("SELECT k FROM %1 ORDER BY id").arg(table)),
                 qPrintable(tag + select.lastError().text()));
        QStringList stored;
        while (select.next())
            stored.append(select.value(0).toString());
        QVERIFY2(!select.lastError().isValid(), qPrintable(tag + select.lastError().text()));
        QCOMPARE(stored, expected);
    };
    verifyKeys(QStringList());

    // A statement the engine rejects outright, its values bound: the write before it is rolled
    // back, its error is the transaction's, and nothing more goes to the connection after it
    QSqlError failure;
    const auto rejected = query.transact([&] {
        QVERIFY(query.executeSql(insert, {QStringLiteral("tx-written"), QStringLiteral("earlier write")}).isActive());

        const QSqlQuery bad = query.executeSql(badInsert, {QStringLiteral("tx-rejected"), QStringLiteral("x")});
        QVERIFY(!bad.isActive());
        QVERIFY(query.hasError());
        failure = query.lastError();

        const QSqlQuery bound = query.executeSql(insert, {QStringLiteral("tx-never"), QStringLiteral("bound")});
        QVERIFY(!bound.isActive());
        QCOMPARE(query.lastError().type(), QSqlError::TransactionError);
        QVERIFY(query.lastError().databaseText().contains(failure.databaseText()));
        QVERIFY(!query.executeSql(QStringLiteral("INSERT INTO %1 (k) VALUES ('tx-never')").arg(table)).isActive());
        QCOMPARE(query.lastError().type(), QSqlError::TransactionError);
    });
    QCOMPARE(rejected.status, TransactionStatus::RolledBack);
    QVERIFY2(failure.databaseText().contains(QStringLiteral("no_such_column")), qPrintable(tag + failure.text()));
    QCOMPARE(rejected.error.text(), failure.text());
    QCOMPARE(query.lastError().text(), failure.text());
    verifyKeys(QStringList());

    // A statement the engine runs and refuses: NOT NULL is the database's to say
    const auto refused = query.transact([&] {
        QVERIFY(query.executeSql(insert, {QStringLiteral("tx-written"), QStringLiteral("earlier write")}).isActive());

        const QSqlQuery nulled = query.executeSql(insert, {nullString(), QStringLiteral("NULL into NOT NULL")});
        QVERIFY(!nulled.isActive());
        QVERIFY(query.hasError());
        failure = query.lastError();
    });
    QCOMPARE(refused.status, TransactionStatus::RolledBack);
    QCOMPARE(refused.error.text(), failure.text());
    QVERIFY2(!failure.databaseText().isEmpty(), qPrintable(tag + failure.text()));
    verifyKeys(QStringList());

    // The overload without values is as it was: a plain statement runs, a plain one that
    // fails ends the transaction too, and a bound statement after it stays off the connection
    QVERIFY(query.executeSql(QStringLiteral("INSERT INTO %1 (k) VALUES ('plain')").arg(table)).isActive());
    const auto plain = query.transact([&] {
        QVERIFY(query.executeSql(QStringLiteral("INSERT INTO %1 (k) VALUES ('tx-plain')").arg(table)).isActive());
        QVERIFY(!query.executeSql(QStringLiteral("INSERT INTO %1 (k, no_such_column) VALUES ('tx-rejected', 'x')")
                                      .arg(table))
                    .isActive());
        failure = query.lastError();
        QVERIFY(!query.executeSql(insert, {QStringLiteral("tx-never"), QStringLiteral("bound")}).isActive());
        QCOMPARE(query.lastError().type(), QSqlError::TransactionError);
        QVERIFY(query.lastError().databaseText().contains(failure.databaseText()));
    });
    QCOMPARE(plain.status, TransactionStatus::RolledBack);
    QCOMPARE(plain.error.text(), failure.text());
    verifyKeys({QStringLiteral("plain")});
}

// Serialized JSON as one bound QString through QPSQL (issue #37): quotes escaped as \", backslashes,
// an apostrophe, Unicode and a \n escape come back as the same text, compared before anything
// parses it. The server keeps standard_conforming_strings at its default, on: the test reads
// the setting and changes nothing.
void RegressionTest::postgresqlJsonText()
{
    EngineFixture fixture(QStringLiteral("postgresql"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    const QString tag = QStringLiteral("[postgresql] ");

    QSqlQuery setting(db);
    QVERIFY2(setting.exec(QStringLiteral("SHOW standard_conforming_strings")), qPrintable(setting.lastError().text()));
    QVERIFY(setting.next());
    qInfo() << "standard_conforming_strings =" << setting.value(0).toString();
    QVERIFY2(setting.value(0).toString() == QStringLiteral("on"),
             "this test runs with the server default, standard_conforming_strings = on, and does not change it");

    QJsonObject event;
    event.insert(QStringLiteral("camera"), QStringLiteral("\u0424\u043E\u0439\u0435\u0435 \"front\""));
    event.insert(QStringLiteral("path"), QStringLiteral("C:\\video\\'24\\"));
    event.insert(QStringLiteral("note"), QStringLiteral("it's\nover two lines"));
    QJsonObject document;
    document.insert(QStringLiteral("events"), QJsonArray{event});
    const QString json = QString::fromUtf8(QJsonDocument(document).toJson(QJsonDocument::Compact));

    // the text has everything it must survive
    for (const QString& part : {QStringLiteral("\\\""), QStringLiteral("\\\\"), QStringLiteral("'"),
                                QStringLiteral("\\n"), QString(QChar(0x0424))})
        QVERIFY2(json.contains(part), qPrintable(QStringLiteral("the serialized JSON does not contain %1").arg(part)));

    const QString key = QStringLiteral("json");
    const QString insert = QStringLiteral("INSERT INTO %1 (k, label) VALUES (?, ?)").arg(fixture.table());
    QVERIFY2(query.executeSql(insert, {key, json}).isActive(), qPrintable(tag + query.lastError().text()));

    // read back and compared as text, before any parsing
    QSqlQuery stored = query.executeSql(QStringLiteral("SELECT label FROM %1 WHERE k = ?").arg(fixture.table()), {key});
    QVERIFY2(stored.isActive(), qPrintable(tag + query.lastError().text()));
    QVERIFY(stored.next());
    const QString text = stored.value(0).toString();
    QCOMPARE(text, json);
    QVERIFY(!stored.next());

    // found by that text as a parameter: the stored text and the bound one are the same to the server
    QSqlQuery byText = query.executeSql(QStringLiteral("SELECT k FROM %1 WHERE label = ?").arg(fixture.table()), {json});
    QVERIFY2(byText.isActive(), qPrintable(tag + query.lastError().text()));
    QVERIFY(byText.next());
    QCOMPARE(byText.value(0).toString(), key);

    // a query of the caller's own reads the same text
    QSqlQuery plain(db);
    QVERIFY(plain.exec(QStringLiteral("SELECT label FROM %1 WHERE k = 'json'").arg(fixture.table())));
    QVERIFY(plain.next());
    QCOMPARE(plain.value(0).toString(), json);

    // ...and it is still the document
    const QJsonDocument parsed = QJsonDocument::fromJson(text.toUtf8());
    QVERIFY(!parsed.isNull());
    QVERIFY(parsed == QJsonDocument(document));
}

/***************************************************************************************/
// SQL Server (issue #13). Compilation only below: no connection, no driver.

void RegressionTest::sqlserver_syntax()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
    QString why;
    const auto t = TableRef("reg").as("t");
    const auto r = TableRef::qualified({"dbo", "roles"}).as("r");

    QVERIFY2(matchesStatement(Selector(t, {t["id"], t["a]b"].as("a]b")}).build(Dialect::SqlServer), QStringLiteral(
        "SELECT [t].[id], [t].[a]]b] AS [a]]b] FROM [reg] AS [t];"), {}, &why), qPrintable(why));

    // bindings follow SQL order: ON, then WHERE; the two values differ, so a
    // swapped order would not match
    QVERIFY2(matchesStatement(Selector(t, {t["id"], r["name"]})
                                  .join(r, (t["role_id"] == r["id"]) && (r["active"] == true))
                                  .where(t["active"] == false)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT [t].[id], [r].[name] FROM [reg] AS [t] INNER JOIN "
                                             "[dbo].[roles] AS [r] ON ([t].[role_id] = [r].[id]) AND ([r].[active] = ?) "
                                             "WHERE [t].[active] = ?;"),
                              QVariantList{true, false}, &why),
             qPrintable(why));
    for (const auto& form : {std::make_pair(Join::LEFT, QStringLiteral("LEFT JOIN")),
                             std::make_pair(Join::RIGHT, QStringLiteral("RIGHT JOIN"))})
    {
        QVERIFY2(matchesStatement(Selector(t, {r["name"]}).join(r, t["role_id"] == r["id"], form.first)
                                      .build(Dialect::SqlServer),
                                  QStringLiteral("SELECT [r].[name] FROM [reg] AS [t] %1 [dbo].[roles] AS [r] "
                                                 "ON [t].[role_id] = [r].[id];").arg(form.second),
                                  {}, &why),
                 qPrintable(why));
    }
    QVERIFY2(matchesStatement(Selector(t, {t["id"], r["id"].as("role")}).crossJoin(r).build(Dialect::SqlServer), QStringLiteral(
        "SELECT [t].[id], [r].[id] AS [role] FROM [reg] AS [t] CROSS JOIN [dbo].[roles] AS [r];"), {}, &why),
             qPrintable(why));

    // OFFSET/FETCH after ORDER BY; a limit alone pages from OFFSET 0
    QVERIFY2(matchesStatement(Selector("reg", {"id"}).orderBy("id", Order::ASC).offset(7).build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[id] FROM [reg] ORDER BY [reg].[id] ASC OFFSET ? ROWS;"),
                              QVariantList{7}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Selector("reg", {"id"}).orderBy("id", Order::ASC).limit(9).build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[id] FROM [reg] ORDER BY [reg].[id] ASC "
                                             "OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;"),
                              QVariantList{0, 9}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Selector("reg", {"id"})
                                  .where(OP::IN("k", QVariantList{QStringLiteral("m1"), QStringLiteral("m2")}))
                                  .orderBy("id", Order::DESC)
                                  .limit(4)
                                  .offset(3)
                                  .build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[id] FROM [reg] WHERE [k] IN (?, ?) ORDER BY [reg].[id] DESC "
                                             "OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;"),
                              QVariantList{QStringLiteral("m1"), QStringLiteral("m2"), 3, 4}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Selector("reg", {"id"}).orderBy("id", Order::ASC).build(Dialect::SqlServer),
                              QStringLiteral("SELECT [reg].[id] FROM [reg] ORDER BY [reg].[id] ASC;"), {}, &why),
             qPrintable(why));

    // OUTPUT INSERTED before VALUES; the returned names are identifiers of the dialect
    QVERIFY2(matchesStatement(Inserter("reg", {"k"}).values({"a"}).values({"b"}).returning({"id", "k"})
                                   .build(Dialect::SqlServer),
                               QStringLiteral("INSERT INTO [reg] ([k]) OUTPUT INSERTED.[id], INSERTED.[k] VALUES (?), (?);"),
                               QVariantList{QStringLiteral("a"), QStringLiteral("b")}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Inserter("reg", {"k"}).values({"a"}).returning({"id"}).build(Dialect::SqlServer),
                               QStringLiteral("INSERT INTO [reg] ([k]) OUTPUT INSERTED.[id] VALUES (?);"),
                               QVariantList{QStringLiteral("a")}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Inserter("reg", {"k"}).values({"a"}).returning({"i]d"}).build(Dialect::SqlServer),
                               QStringLiteral("INSERT INTO [reg] ([k]) OUTPUT INSERTED.[i]]d] VALUES (?);"),
                               QVariantList{QStringLiteral("a")}, &why),
             qPrintable(why));
    QVERIFY2(matchesStatement(Inserter("reg", {"k"}).values({"a"}).returning({"id"}).build(),
                               QStringLiteral("INSERT INTO \"reg\" (\"k\") VALUES (?) RETURNING \"id\";"),
                               QVariantList{QStringLiteral("a")}, &why),
             qPrintable(why));
}

void RegressionTest::sqlserver_refusals()
{
    using namespace QSqlBuilder;
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const auto refusal = [](const CompilationResult& result, const QString& expected) {
        const auto* error = std::get_if<CompileError>(&result);
        return error && error->message.contains(expected);
    };
    const auto strings = [](int count) {
        QVariantList values;
        for (int i = 0; i < count; ++i)
            values << QString::number(i);
        return values;
    };
    const auto bindingCount = [](const CompilationResult& result) -> int {
        const auto* statement = std::get_if<CompiledQuery>(&result);
        return statement ? statement->bindings().size() : -1;
    };

    // OFFSET/FETCH follows ORDER BY
    QVERIFY2(refusal(Selector("reg", {"id"}).limit(9).build(Dialect::SqlServer), QStringLiteral("orderBy()")),
             "a limit without ORDER BY compiled for SQL Server");
    QVERIFY2(refusal(Selector("reg", {"id"}).offset(7).build(Dialect::SqlServer), QStringLiteral("orderBy()")),
             "an offset without ORDER BY compiled for SQL Server");
    QVERIFY2(refusal(Selector("reg", {"id"}).limit(9).offset(7).build(Dialect::SqlServer), QStringLiteral("orderBy()")),
             "a page without ORDER BY compiled for SQL Server");

    // A blank sort input would pass for a sort order in that guard, and it is no
    // ORDER BY anywhere, as a name or as an expression; a negative offset is no
    // page position on SQL Server
    QVERIFY2(refusal(Selector("reg", {"id"}).orderBy("", Order::ASC).offset(7).build(Dialect::SqlServer),
                     QStringLiteral("identifier")),
             "a blank ORDER BY paged on SQL Server");
    QVERIFY2(refusal(Selector("reg", {"id"}).orderBy(RawSql("   "), Order::DESC).limit(9).build(Dialect::SqlServer),
                     QStringLiteral("RawSql")),
             "a whitespace ORDER BY paged on SQL Server");
    QVERIFY2(refusal(Selector("reg", {"id"}).orderBy("", Order::ASC).build(), QStringLiteral("identifier")),
             "a blank ORDER BY compiled for PostgreSQL");
    QVERIFY2(refusal(Selector("reg", {"id"}).orderBy("", Order::ASC).build(Dialect::SQLite),
                     QStringLiteral("identifier")),
             "a blank ORDER BY compiled for SQLite");
    QVERIFY2(refusal(Selector("reg", {"id"}).orderBy("id", Order::ASC).offset(-1).build(Dialect::SqlServer),
                     QStringLiteral("negative")),
             "a negative OFFSET compiled for SQL Server");
    QVERIFY2(refusal(Selector("reg", {"id"}).orderBy("id", Order::ASC).offset(-1).limit(9).build(Dialect::SqlServer),
                     QStringLiteral("negative")),
             "a negative OFFSET with a limit compiled for SQL Server");

    // The parameter budget is 2093 per statement: measured through QODBC on the
    // tested drivers, the server's own limit being 2100
    QCOMPARE(bindingCount(Selector("reg", {"id"}).where(OP::IN("k", strings(2093))).build(Dialect::SqlServer)), 2093);
    QVERIFY2(refusal(Selector("reg", {"id"}).where(OP::IN("k", strings(2094))).build(Dialect::SqlServer),
                     QStringLiteral("2093")),
             "2094 SELECT parameters compiled for SQL Server");
    // NOT IN binds what IN binds
    QCOMPARE(bindingCount(Selector("reg", {"id"}).where(OP::NOT_IN("k", strings(2093))).build(Dialect::SqlServer)), 2093);
    QVERIFY2(refusal(Selector("reg", {"id"}).where(OP::NOT_IN("k", strings(2094))).build(Dialect::SqlServer),
                     QStringLiteral("2093")),
             "2094 NOT IN parameters compiled for SQL Server");
    QVERIFY2(refusal(Updater(QSqlBuilder::TableRef("reg")).set("k", "x").where(OP::IN("k", strings(2094))).build(Dialect::SqlServer),
                     QStringLiteral("2093")),
             "2094 UPDATE parameters compiled for SQL Server");
    QVERIFY2(refusal(Deleter(QSqlBuilder::TableRef("reg")).where(OP::IN("k", strings(2094))).build(Dialect::SqlServer), QStringLiteral("2093")),
             "2094 DELETE parameters compiled for SQL Server");
    // no such budget elsewhere
    QCOMPARE(bindingCount(Selector("reg", {"id"}).where(OP::IN("k", strings(2100))).build()), 2100);
    QCOMPARE(bindingCount(Selector("reg", {"id"}).where(OP::IN("k", strings(2100))).build(Dialect::SQLite)), 2100);

    // ... and the server takes 1000 rows in one VALUES list
    const auto bulk = [](int rows) {
        auto insert = Inserter("reg", {"k"}).values({QStringLiteral("row0")});
        for (int i = 1; i < rows; ++i)
            insert = std::move(insert).values({QString::number(i)});
        return insert;
    };
    QCOMPARE(bindingCount(bulk(1000).build(Dialect::SqlServer)), 1000);
    const auto tooMany = bulk(1001).build(Dialect::SqlServer);
    QVERIFY2(refusal(tooMany, QStringLiteral("1000")) && refusal(tooMany, QStringLiteral("1001")),
             "1001 rows compiled for SQL Server");
    QCOMPARE(bindingCount(bulk(1001).build()), 1001);

    // rows within the list limit can still exceed the parameter budget
    auto wide = Inserter("reg", {"a", "b", "c"}).values({0, 0, 0});
    for (int i = 1; i < 1000; ++i)
        wide = std::move(wide).values({i, i, i});
    QVERIFY2(refusal(wide.build(Dialect::SqlServer), QStringLiteral("2093")),
             "3000 INSERT parameters compiled for SQL Server");

    QVERIFY2(refusal(Inserter("reg", {"k"}).values({"a"}).returning({" "}).build(Dialect::SqlServer),
                     QStringLiteral("nonempty")),
             "a blank returned column compiled for SQL Server");
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

/***************************************************************************************/
// SQL Server on the configured server: the opt-in target of the fixture.

void RegressionTest::sqlserverJoins()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlserver"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    QVERIFY2(query.executeSql(QStringLiteral("CREATE TABLE #qsqlb_roles (id bigint PRIMARY KEY, "
                                              "name nvarchar(64), amount bigint, active bit)"))
                 .isActive(),
             qPrintable(query.lastError().text()));
    Query roles(db);
    const auto defined = roles.insert(QStringLiteral("#qsqlb_roles"), {"id", "name", "amount", "active"})
                             .values({1, QStringLiteral("admin"), 10, true})
                             .values({2, QStringLiteral("user"), 20, true})
                             .values({3, QStringLiteral("ghost"), 30, false})
                             .execute();
    QVERIFY2(defined.succeeded(), qPrintable(defined.error.text()));
    QCOMPARE(defined.rowsAffected, 3);
    const auto members = query.insert(fixture.table(), {"k", "amount"})
                             .values({QStringLiteral("m1"), 10})
                             .values({QStringLiteral("m2"), 20})
                             .values({QStringLiteral("m3"), 10})
                             .values({QStringLiteral("m4"), nullLongLong()})
                             .execute();
    QVERIFY2(members.succeeded(), qPrintable(members.error.text()));
    QCOMPARE(members.rowsAffected, 4);

    const auto m = TableRef(fixture.table()).as("m");
    const auto r = TableRef(QStringLiteral("#qsqlb_roles")).as("r");

    const QList<QVariantMap> inner = query.select(m, {m["k"], r["name"].as("role")})
                                   .join(r, m["amount"] == r["amount"])
                                   .orderBy(QStringLiteral("k"), Order::ASC)
                                   .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QStringList pairs;
    for (const QVariantMap& row : inner)
        pairs << row.value(QStringLiteral("k")).toString() + QLatin1Char('=')
            + row.value(QStringLiteral("role")).toString();
    QCOMPARE(pairs, (QStringList{QStringLiteral("m1=admin"), QStringLiteral("m2=user"), QStringLiteral("m3=admin")}));

    // One bound value in the join condition and a different one in WHERE: the
    // compiled order is pinned, the result depends on it, and the same statement
    // with the two values swapped does not give that result
    const auto activeRoleNamed = [&query, &m, &r](const QVariant& active, const QVariant& name) {
        return query.select(m, {m["k"], r["name"]})
            .join(r, (m["amount"] == r["amount"]) && OP::EQ(r["active"], active))
            .where(OP::IN(r["name"], QVariantList{name}))
            .orderBy(QStringLiteral("k"), Order::ASC);
    };
    QString why;
    QVERIFY2(matchesStatement(activeRoleNamed(true, QStringLiteral("admin")).build(), QStringLiteral(
        "SELECT [m].[k], [r].[name] FROM [%1] AS [m] INNER JOIN [#qsqlb_roles] AS [r] "
        "ON ([m].[amount] = [r].[amount]) AND ([r].[active] = ?) "
        "WHERE [r].[name] IN (?) ORDER BY [k] ASC;").arg(fixture.table()),
        QVariantList{true, QStringLiteral("admin")}, &why),
        qPrintable(why));
    QCOMPARE(resultKeys(activeRoleNamed(true, QStringLiteral("admin")).execute().rows),
             (QStringList{QStringLiteral("m1"), QStringLiteral("m3")}));
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    const auto swapped = activeRoleNamed(QStringLiteral("admin"), true).execute();
    QVERIFY(swapped.rows.isEmpty());
    QVERIFY2(!swapped, "the swapped values gave the same result: ON must bind the bit and WHERE the name");

    const QList<QVariantMap> left = query.select(m, {m["k"], r["name"]})
                                  .join(r, m["amount"] == r["amount"], Join::LEFT)
                                  .orderBy(QStringLiteral("k"), Order::ASC)
                                  .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(left), (QStringList{QStringLiteral("m1"), QStringLiteral("m2"), QStringLiteral("m3"),
                                            QStringLiteral("m4")}));
    QVERIFY(left.last().value(QStringLiteral("name")).isNull());

    // RIGHT JOIN keeps the role without a member; CROSS JOIN pairs every row with every role
    const QList<QVariantMap> right = query.select(m, {m["k"], r["name"]})
                                   .join(r, m["amount"] == r["amount"], Join::RIGHT)
                                   .execute().rows;
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(right.size(), 4);
    QSet<QString> names;
    for (const QVariantMap& row : right)
        names.insert(row.value(QStringLiteral("name")).toString());
    QCOMPARE(names, (QSet<QString>{QStringLiteral("admin"), QStringLiteral("user"), QStringLiteral("ghost")}));
    QCOMPARE(query.select(m, {m["k"]}).crossJoin(r).execute().rows.size(), 12);
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));

    // a bare name shared by both sources is the server's error, never a guess
    QVERIFY(query.select(m, {m["k"]})
                .join(r, m["amount"] == r["amount"])
                .where(OP::EQ("amount", 10))
                .execute().rows
                .isEmpty());
    QVERIFY2(query.hasError() && query.lastError().databaseText().contains(QStringLiteral("amount")),
             qPrintable(query.lastError().text()));
}

void RegressionTest::sqlserverPagination()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlserver"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    auto insert = std::move(query.insert(fixture.table(), {"k"})).values({QStringLiteral("p01")});
    for (int i = 2; i <= 12; ++i)
        insert = std::move(insert).values({QStringLiteral("p%1").arg(i, 2, 10, QLatin1Char('0'))});
    const auto seeded = std::move(insert).execute();
    QVERIFY2(seeded.succeeded(), qPrintable(seeded.error.text()));
    QCOMPARE(seeded.rowsAffected, 12);

    QString why;
    QVERIFY2(matchesStatement(query.select(fixture.table(), {"k"}).orderBy("id", Order::ASC).offset(3).limit(4).build(),
                              QStringLiteral("SELECT [%1].[k] FROM [%1] ORDER BY [%1].[id] ASC "
                                             "OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;")
                                  .arg(fixture.table()),
                              QVariantList{3, 4}, &why),
             qPrintable(why));

    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).orderBy("id", Order::ASC).offset(10).execute().rows),
             (QStringList{QStringLiteral("p11"), QStringLiteral("p12")}));
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).orderBy("id", Order::ASC).limit(3).execute().rows),
             (QStringList{QStringLiteral("p01"), QStringLiteral("p02"), QStringLiteral("p03")}));
    QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).orderBy("id", Order::DESC).offset(3).limit(4).execute().rows),
             (QStringList{QStringLiteral("p09"), QStringLiteral("p08"), QStringLiteral("p07"), QStringLiteral("p06")}));
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    // a page past the end is empty, not an error
    QVERIFY(query.select(fixture.table(), {"k"}).orderBy("id", Order::ASC).offset(12).limit(4).execute().rows.isEmpty());
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));

    // refused before the driver: OFFSET/FETCH needs the sort order
    const auto unsorted = query.select(fixture.table(), {"k"}).limit(4).execute();
    QCOMPARE(unsorted.status, QSqlBuilder::SelectResult::Status::CompileError);
    QVERIFY(unsorted.rows.isEmpty());
    QVERIFY2(unsorted.error.databaseText().contains(QStringLiteral("orderBy()")), qPrintable(unsorted.error.text()));
}

void RegressionTest::sqlserverTransactionRollback()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlserver"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);
    QSqlError failure;
    const auto tx = query.transact([&] {
        QVERIFY(query.insert(fixture.table(), {"k"}).values({QStringLiteral("tx-rolled-back")}).execute());

        // NULL into the NOT NULL column: the server rejects this one statement
        const auto refused = query.insert(fixture.table(), {"k", "label"}).values({nullString(), QStringLiteral("x")}).execute();
        QVERIFY(!refused);
        failure = refused.error;

        // from then on nothing more reaches the connection
        const auto skipped = query.insert(fixture.table(), {"k"}).values({QStringLiteral("tx-skipped")}).execute();
        QCOMPARE(skipped.status, ExecutionResult::Status::TransactionFailed);
    });
    QCOMPARE(tx.status, TransactionStatus::RolledBack);
    QCOMPARE(tx.error, failure);
    QVERIFY(query.select(fixture.table(), {"k"}).execute().rows.isEmpty());
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));

    const auto committed = query.transact([&] {
        QVERIFY(query.insert(fixture.table(), {"k"}).values({QStringLiteral("tx-a")}).execute());
        QVERIFY(query.update(fixture.table()).set("label", QStringLiteral("set")).where(OP::EQ("k", QStringLiteral("tx-a"))).execute());
    });
    QVERIFY2(committed.committed(), qPrintable(committed.error.text()));
    const QList<QVariantMap> stored = query.select(fixture.table(), {"k", "label"}).execute().rows;
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.first().value(QStringLiteral("label")).toString(), QStringLiteral("set"));

    // an exception from the callback rolls back as well
    bool caught = false;
    try
    {
        query.transact([&] {
            query.insert(fixture.table(), {"k"}).values({QStringLiteral("tx-thrown")}).execute();
            throw std::runtime_error("abort");
        });
    }
    catch (const std::runtime_error&)
    {
        caught = true;
    }
    QVERIFY(caught);
    QVERIFY(query.select(fixture.table(), {"k"}).where(OP::EQ("k", QStringLiteral("tx-thrown"))).execute().rows.isEmpty());
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
}

void RegressionTest::sqlserverInsertLimits()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlserver"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);

    // 1000 rows is what one VALUES list may hold
    auto thousand = std::move(query.insert(fixture.table(), {"k"})).values({QStringLiteral("bulk0")});
    for (int i = 1; i < 1000; ++i)
        thousand = std::move(thousand).values({QStringLiteral("bulk%1").arg(i)});
    const auto inserted = std::move(thousand).execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));
    QCOMPARE(inserted.rowsAffected, 1000);

    auto tooMany = std::move(query.insert(fixture.table(), {"k"})).values({QStringLiteral("bulk0")});
    for (int i = 1; i < 1001; ++i)
        tooMany = std::move(tooMany).values({QStringLiteral("bulk%1").arg(i)});
    QVERIFY(std::holds_alternative<CompileError>(tooMany.build()));
    const auto refused = std::move(tooMany).execute();
    QCOMPARE(refused.status, ExecutionResult::Status::CompileError);
    QVERIFY2(refused.error.databaseText().contains(QStringLiteral("1000")), qPrintable(refused.error.text()));
    QCOMPARE(query.select(fixture.table(), {"k"}).execute().rows.size(), 1000);
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));

    // ... and the prepared RPC leaves room for 2093 parameters of the statement's own:
    // 13 columns times 161 rows is exactly that budget
    QString ddl = QStringLiteral("CREATE TABLE #qsqlb_budget (id int IDENTITY PRIMARY KEY");
    QStringList budgetColumns;
    for (int column = 1; column <= 13; ++column)
    {
        const QString name = QStringLiteral("c%1").arg(column, 2, 10, QLatin1Char('0'));
        budgetColumns << name;
        ddl += QStringLiteral(", [%1] nvarchar(50)").arg(name);
    }
    QVERIFY2(query.executeSql(ddl + QLatin1Char(')')).isActive(), qPrintable(query.lastError().text()));
    Query budget(db);

    const auto bulkRows = [&budget, &budgetColumns](int rows) {
        QVariantList first;
        for (int column = 0; column < 13; ++column)
            first << QStringLiteral("0");
        auto insert = std::move(budget.insert(QStringLiteral("#qsqlb_budget"), budgetColumns)).values(first);
        QVariantList row;
        for (int i = 1; i < rows; ++i)
        {
            row.clear();
            for (int column = 0; column < 13; ++column)
                row << QString::number(i * 100 + column);
            insert = std::move(insert).values(row);
        }
        return insert;
    };

    auto full = bulkRows(161);
    const auto built = full.build();
    if (const auto* error = std::get_if<CompileError>(&built))
        QFAIL(qPrintable(error->message));
    QCOMPARE(std::get<CompiledQuery>(built).bindings().size(), 2093);
    const auto atLimit = std::move(full).execute();
    QVERIFY2(atLimit.succeeded(), qPrintable(atLimit.error.text()));
    QCOMPARE(atLimit.rowsAffected, 161);

    auto over = bulkRows(162);
    QVERIFY(std::holds_alternative<CompileError>(over.build()));
    const auto overRefused = std::move(over).execute();
    QCOMPARE(overRefused.status, ExecutionResult::Status::CompileError);
    QVERIFY2(overRefused.error.databaseText().contains(QStringLiteral("2093")), qPrintable(overRefused.error.text()));
    QCOMPARE(budget.select(TableRef(QStringLiteral("#qsqlb_budget")), columns({QStringLiteral("id")})).execute().rows.size(), 161);
    QVERIFY2(!budget.hasError(), qPrintable(budget.lastError().text()));
}

void RegressionTest::sqlserverOutputRefusals()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlserver"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    Query query(db);

    // OUTPUT without INTO is refused by the server while the target has an enabled
    // trigger for that statement, here an INSERT trigger: a rule about the table
    // that no builder can see. (Not a #temporary table: SQL Server does not allow
    // triggers on those.) The trigger is schema-scoped, so it takes the table's
    // unique suffix: concurrent runs on one disposable database must not collide.
    ScopedTable triggerTable(db, QStringLiteral("CREATE TABLE %1 (id int IDENTITY PRIMARY KEY, k nvarchar(10))"));
    QString error;
    QVERIFY2(triggerTable.create(&error), qPrintable(error));
    const QString trigger = QStringLiteral("qsqlb_trig_") + triggerTable.suffix();
    QVERIFY2(query.executeSql(QStringLiteral("CREATE TRIGGER %1 ON %2 AFTER INSERT AS BEGIN SET NOCOUNT ON; END")
                                  .arg(trigger, triggerTable.name()))
                 .isActive(),
             qPrintable(query.lastError().text()));
    Query withTrigger(db);
    const auto refused = withTrigger.insert(triggerTable.name(), {"k"}).values({QStringLiteral("t")}).returning({"id"}).execute();
    QCOMPARE(refused.status, ExecutionResult::Status::ExecError);
    QVERIFY2(refused.error.databaseText().contains(QStringLiteral("OUTPUT")), qPrintable(refused.error.text()));
    const QList<QVariantMap> untouched = withTrigger.select(triggerTable.name(), {"k"}).execute().rows;
    QVERIFY2(!withTrigger.hasError(), qPrintable(withTrigger.lastError().text()));
    QVERIFY(untouched.isEmpty());
    // the plain INSERT does not need OUTPUT
    QVERIFY2(withTrigger.insert(triggerTable.name(), {"k"}).values({QStringLiteral("t")}).execute(),
             qPrintable(withTrigger.lastError().text()));
    QCOMPARE(withTrigger.select(triggerTable.name(), {"k"}).execute().rows.size(), 1);
    QVERIFY2(!withTrigger.hasError(), qPrintable(withTrigger.lastError().text()));

    // An untyped QVariant() is bound by QODBC as a varbinary NULL, which SQL Server
    // cannot convert to a date: a NULL needs the type of its column
    const auto untyped = query.insert(fixture.table(), {"k", "day"}).values({QStringLiteral("untyped"), QVariant()}).execute();
    QCOMPARE(untyped.status, ExecutionResult::Status::ExecError);
    QVERIFY2(untyped.error.databaseText().contains(QStringLiteral("varbinary")), qPrintable(untyped.error.text()));
    if (fixture.bindsDateParameters())
    {
        QVERIFY2(query.insert(fixture.table(), {"k", "day"}).values({QStringLiteral("typed"), nullDate()}).execute(),
                 qPrintable(query.lastError().text()));
        QCOMPARE(resultKeys(query.select(fixture.table(), {"k"}).where(OP::IS_NULL(QStringLiteral("day"))).execute().rows),
                 (QStringList{QStringLiteral("typed")}));
    }

    // The key comes back as the column returning() names, OUTPUT INSERTED.[id] here; nothing
    // else is asked of the driver for it
    const auto keyed = query.insert(fixture.table(), {"k"}).values({QStringLiteral("keyed")}).returning({"id"}).execute();
    QVERIFY2(keyed.succeeded(), qPrintable(keyed.error.text()));
    QCOMPARE(keyed.rows.size(), 1);
    QVERIFY(keyed.rows.first().value(QStringLiteral("id")).toLongLong() > 0);

    // Without returning() no key is asked for or discovered, whatever the Query was given as one
    const auto unkeyed = query.insert(fixture.table(), {"k"}).values({QStringLiteral("unkeyed")}).execute();
    QVERIFY2(unkeyed.succeeded(), qPrintable(unkeyed.error.text()));
    QVERIFY(unkeyed.rows.isEmpty());
}

// Issue #1: a file as QByteArray into varbinary(max) through QODBC. The legacy
// builder spliced the bytes into the SQL text as a string, and the server
// answered "Implicit conversion from data type varchar(max) to varbinary(max)
// is not allowed". The prepared path binds the bytes.
void RegressionTest::issue1_binary_file_insert()
{
    using namespace QSqlBuilder;
    EngineFixture fixture(QStringLiteral("sqlserver"), m_tempDir.path());
    if (fixture.status() == EngineFixture::Unavailable)
        QSKIP(qPrintable(fixture.reason()));
    QVERIFY2(fixture.status() == EngineFixture::Ready, qPrintable(fixture.reason()));

    QSqlDatabase db = fixture.connection();
    // QODBC's metadata does not list the primary key of a #temporary table: returning() names
    // the column instead, and no key is discovered
    Query files(db);
    QVERIFY2(files.executeSql(QStringLiteral("CREATE TABLE #qsqlb_files (id bigint IDENTITY(1,1) PRIMARY KEY, "
                                              "customer_id int NOT NULL, file_name nvarchar(4000) NOT NULL, "
                                              "file_binary varbinary(max))"))
                 .isActive(),
             qPrintable(files.lastError().text()));
    const TableRef filesTable(QStringLiteral("#qsqlb_files"));
    const auto customerColumns = columns({QStringLiteral("customer_id"), QStringLiteral("file_name"),
                                          QStringLiteral("file_binary")});

    // one mebibyte with NUL bytes at the start, the middle, the end and every 256th position
    QByteArray fileBinary(1 << 20, Qt::Uninitialized);
    for (int i = 0; i < fileBinary.size(); ++i)
        fileBinary[i] = char((i * 31 + (i >> 8)) & 0xff);
    fileBinary[0] = '\0';
    fileBinary[fileBinary.size() / 2] = '\0';
    fileBinary[fileBinary.size() - 1] = '\0';
    const int customerId = 42;
    const std::string fileName = QStringLiteral("\u0414\u043E\u0433\u043E\u0432\u043E\u0440 #1.bin").toStdString();

    // the reported call, in shape, with the row key asked for explicitly
    const auto inserted = files.insert(QStringLiteral("#qsqlb_files"), {"customer_id", "file_name", "file_binary"})
                              .values({customerId, fileName.data(), fileBinary})
                              .returning({"id"})
                              .execute();
    QVERIFY2(inserted.succeeded(), qPrintable(inserted.error.text()));
    QCOMPARE(inserted.rows.size(), 1);
    const qlonglong rowId = inserted.rows.first().value(QStringLiteral("id")).toLongLong();
    QVERIFY(rowId > 0);

    const auto stored = files.select(filesTable, customerColumns)
                           .where(OP::EQ("id", rowId))
                           .execute();
    QVERIFY2(stored.succeeded(), qPrintable(stored.error.text()));
    QCOMPARE(stored.rows.size(), 1);
    const QVariantMap row = stored.rows.first();
    QCOMPARE(row.value(QStringLiteral("file_binary")).toByteArray(), fileBinary);
    QVERIFY(!row.value(QStringLiteral("file_binary")).isNull());
    QCOMPARE(row.value(QStringLiteral("customer_id")).toInt(), customerId);
    QCOMPARE(row.value(QStringLiteral("file_name")).toString(), QString::fromStdString(fileName));

    // the same through execute(): an empty (non-null) file, a file of NUL bytes, and an UPDATE
    const auto empty = files.insert(QStringLiteral("#qsqlb_files"), {"customer_id", "file_name", "file_binary"})
                           .values({43, QStringLiteral("empty.bin"), QByteArray("")})
                           .execute();
    QVERIFY2(empty.succeeded(), qPrintable(empty.error.text()));

    const QByteArray zeros(4096, '\0');
    const auto nul = files.insert(QStringLiteral("#qsqlb_files"), {"customer_id", "file_name", "file_binary"})
                         .values({44, QStringLiteral("zeros.bin"), zeros})
                         .returning({"id", "file_binary"})
                         .execute();
    QVERIFY2(nul.succeeded(), qPrintable(nul.error.text()));
    QCOMPARE(nul.rows.size(), 1);
    QVERIFY(!nul.rows.first().value(QStringLiteral("file_binary")).isNull());
    QCOMPARE(nul.rows.first().value(QStringLiteral("file_binary")).toByteArray(), zeros);

    QByteArray replacement(70000, Qt::Uninitialized);
    for (int i = 0; i < replacement.size(); ++i)
        replacement[i] = char(255 - (i & 0xff));
    const auto updated = files.update(QStringLiteral("#qsqlb_files")).set("file_binary", replacement).where(OP::EQ("id", rowId)).execute();
    QVERIFY2(updated.succeeded(), qPrintable(updated.error.text()));
    QCOMPARE(updated.rowsAffected, 1);
    // read back by the row key: SQL Server cannot compare varbinary(max) with the
    // image type QODBC gives a bound QByteArray
    const QList<QVariantMap> rewritten = files.select(filesTable, customerColumns).where(OP::EQ("id", rowId)).execute().rows;
    QVERIFY2(!files.hasError(), qPrintable(files.lastError().text()));
    QCOMPARE(rewritten.size(), 1);
    QCOMPARE(rewritten.first().value(QStringLiteral("file_binary")).toByteArray(), replacement);

    const QList<QVariantMap> emptied = files.select(filesTable, columns({QStringLiteral("file_binary")}))
                                        .where(OP::EQ("file_name", QStringLiteral("empty.bin")))
                                        .execute().rows;
    QCOMPARE(emptied.size(), 1);
    QVERIFY(!emptied.first().value(QStringLiteral("file_binary")).isNull());
    QCOMPARE(emptied.first().value(QStringLiteral("file_binary")).toByteArray().size(), 0);

    // NULL stays NULL, bound as the binary kind the column takes
    const auto nulled = files.update(QStringLiteral("#qsqlb_files")).set("file_binary", nullByteArray())
                            .where(OP::EQ("file_name", QStringLiteral("zeros.bin")))
                            .execute();
    QVERIFY2(nulled.succeeded(), qPrintable(nulled.error.text()));
    QCOMPARE(columnValues(files.select(filesTable, columns({QStringLiteral("file_name")}))
                                  .where(OP::IS_NULL("file_binary"))
                                  .execute().rows,
                              QStringLiteral("file_name")),
             (QStringList{QStringLiteral("zeros.bin")}));
    QVERIFY2(!files.hasError(), qPrintable(files.lastError().text()));
}

QTEST_GUILESS_MAIN(RegressionTest)
#include "tst_regression.moc"
