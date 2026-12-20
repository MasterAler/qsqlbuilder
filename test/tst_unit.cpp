#include <QtTest>

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTemporaryDir>
#include <QVariant>
#include <QVersionNumber>

#include "Config.h"
#include "Query.h"
#include "Selector.h"
#include "Inserter.h"
#include "Deleter.h"
#include "Updater.h"

/*
 * Unit tests for QSqlBuilder.
 *
 * Two groups, none requires an external database or network access:
 * 1. Pure SQL composition tests (OP clauses, value escaping).
 * 2. Builder flow tests against a disposable SQLite database file
 *    created in a temporary directory at runtime.
 *
 * Recorded baseline limitations (kept visible instead of hidden):
 * - Qt 5.15.2 bundles SQLite 3.33, while INSERT ... RETURNING needs
 *   SQLite >= 3.35; insert-path tests are skipped there with a message.
 * - QSQLITE rejects nested BEGIN, so the nested transaction test asserts
 *   the SQLite outcome; on PostgreSQL the legacy behavior is different.
 */
class sqlbuilder_unit_test : public QObject
{
    Q_OBJECT

public:
    sqlbuilder_unit_test() = default;
    ~sqlbuilder_unit_test() = default;

private slots:
    void initTestCase();

    // pure SQL composition, no database involved
    void test_escape_int();
    void test_escape_string();
    void test_escape_string_quotes();
    void test_escape_string_trimmed();
    void test_escape_bool();
    void test_escape_null();
    void test_escape_date_time();
    void test_escape_bytearray_hex();
    void test_escape_bytearray_null();
    void test_escape_default_fallback();

    void test_clause_eq();
    void test_clause_comparisons();
    void test_clause_in();
    void test_clause_is_null();
    void test_clause_composition();
    void test_join_order_enum_rendering();

    // builder flows on a disposable SQLite database
    void test_query_metadata();
    void test_raw_sql();
    void test_select_basic();
    void test_select_star();
    void test_where_operations();
    void test_select_functions();
    void test_insert_returning();
    void test_insert_wrong_usage();
    void test_insert_in_transaction();
    void test_update();
    void test_delete();
    void test_transaction_commit();
    void test_transaction_rollback();
    void test_nested_transaction();
    void test_join();
    void test_join_disambiguation();
    void test_multiple_joins();
    void test_error_reporting();
    void test_column_getter();

private:
    bool exec(const QString& sql);

    QTemporaryDir   m_tempDir;
    QString         m_sqliteVersion;
    bool            m_sqliteAvailable {false};
    bool            m_returningSupported {false};

    static const QString TARGET_TABLE;
    static const QString SECOND_TABLE;
    static const QString THIRD_TABLE;
};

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

    const QString dbFile = m_tempDir.path() + QStringLiteral("/qsqlbuilder_unit.sqlite");
    Config::setConnectionParams(QStringLiteral("QSQLITE"), QString(), dbFile, QString(), QString());
    Query::setQueryLoggingEnabled(false);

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
        Query versionQuery;
        QSqlQuery version = versionQuery.performSQL(QStringLiteral("SELECT sqlite_version();"));
        if (!versionQuery.hasError() && version.next())
            m_sqliteVersion = version.value(0).toString();
    }
    m_returningSupported = QVersionNumber::fromString(m_sqliteVersion) >= QVersionNumber(3, 35);
    if (!m_returningSupported)
        qWarning() << "SQLite" << m_sqliteVersion << "has no INSERT ... RETURNING support (needs >= 3.35);"
                   << "insert-path tests will be skipped (known baseline on Qt 5.15.2, SQLite 3.33)";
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
    Query query;
    query.performSQL(sql);
    if (query.hasError())
        qWarning() << "SQL failed:" << sql << query.lastError().text();
    return !query.hasError();
}

void sqlbuilder_unit_test::test_escape_int()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant(42)), QStringLiteral("'42'"));
    QCOMPARE(OP::Clause::escapeValue(QVariant(42u)), QStringLiteral("'42'"));
}

void sqlbuilder_unit_test::test_escape_string()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant(QStringLiteral("LOL"))), QStringLiteral("'LOL'"));
}

void sqlbuilder_unit_test::test_escape_string_quotes()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant(QStringLiteral("O'Brien"))), QStringLiteral("'O''Brien'"));
}

void sqlbuilder_unit_test::test_escape_string_trimmed()
{
    // legacy behavior: string data is trimmed before escaping
    QCOMPARE(OP::Clause::escapeValue(QVariant(QStringLiteral("  padded  "))), QStringLiteral("'padded'"));
}

void sqlbuilder_unit_test::test_escape_bool()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant(true)), QStringLiteral("'1'"));
    QCOMPARE(OP::Clause::escapeValue(QVariant(false)), QStringLiteral("'0'"));
}

void sqlbuilder_unit_test::test_escape_null()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant()), QStringLiteral("NULL"));
    // null QString is null, not an empty string literal
    QCOMPARE(OP::Clause::escapeValue(QVariant(QString())), QStringLiteral("NULL"));
}

void sqlbuilder_unit_test::test_escape_date_time()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant(QDate(2026, 12, 20))), QStringLiteral("'2026-12-20'"));
    QCOMPARE(OP::Clause::escapeValue(QVariant(QTime(10, 30, 5))), QStringLiteral("'10:30:05'"));
    QCOMPARE(OP::Clause::escapeValue(QVariant(QDateTime(QDate(2026, 12, 20), QTime(10, 30, 5)))),
             QStringLiteral("'2026-12-20T10:30:05'"));
    QCOMPARE(OP::Clause::escapeValue(QVariant(QDate())), QStringLiteral("NULL"));
}

void sqlbuilder_unit_test::test_escape_bytearray_hex()
{
    QByteArray bytes;
    bytes.append('\x00');
    bytes.append('\x01');
    bytes.append('\xff');
    // issue #1 background: binary data is rendered as a plain hex string
    QCOMPARE(OP::Clause::escapeValue(QVariant(bytes)), QStringLiteral("'0001ff'"));
}

void sqlbuilder_unit_test::test_escape_bytearray_null()
{
    // default-constructed QByteArray is null (SQL NULL); an empty literal
    // array is a distinct non-null value on Qt 5 and Qt 6 ('')
    QCOMPARE(OP::Clause::escapeValue(QVariant(QByteArray())), QStringLiteral("NULL"));
    QCOMPARE(OP::Clause::escapeValue(QVariant(QByteArray(""))), QStringLiteral("''"));
}

void sqlbuilder_unit_test::test_escape_default_fallback()
{
    QCOMPARE(OP::Clause::escapeValue(QVariant(3.5)), QStringLiteral("'3.5'"));
}

/***************************************************************************************/

void sqlbuilder_unit_test::test_clause_eq()
{
    QCOMPARE(OP::EQ(QStringLiteral("_id"), 42).getSQl(), QStringLiteral("\"_id\" = '42'"));
    QCOMPARE(OP::EQ(QStringLiteral("name"), QStringLiteral("LOL")).getSQl(), QStringLiteral("\"name\" = 'LOL'"));
    QCOMPARE(OP::EQ(QStringLiteral("descr"), QStringLiteral("O'Brien")).getSQl(), QStringLiteral("\"descr\" = 'O''Brien'"));
    QCOMPARE(OP::EQ(QStringLiteral("some_date"), QDate(2026, 12, 20)).getSQl(),
             QStringLiteral("\"some_date\" = '2026-12-20'"));
}

void sqlbuilder_unit_test::test_clause_comparisons()
{
    QCOMPARE(OP::NEQ(QStringLiteral("_id"), 42).getSQl(), QStringLiteral("\"_id\" != '42'"));
    QCOMPARE(OP::LT(QStringLiteral("_id"), 100).getSQl(), QStringLiteral("\"_id\" < '100'"));
    QCOMPARE(OP::GT(QStringLiteral("_id"), 100).getSQl(), QStringLiteral("\"_id\" > '100'"));
    QCOMPARE(OP::LE(QStringLiteral("_id"), 100).getSQl(), QStringLiteral("\"_id\" <= '100'"));
    QCOMPARE(OP::GE(QStringLiteral("_id"), 100).getSQl(), QStringLiteral("\"_id\" >= '100'"));
}

void sqlbuilder_unit_test::test_clause_in()
{
    QCOMPARE(OP::IN(QStringLiteral("_id"), QVariantList {2, 31}).getSQl(),
             QStringLiteral("\"_id\" IN ('2','31')"));
}

void sqlbuilder_unit_test::test_clause_is_null()
{
    QCOMPARE(OP::IS_NULL(QStringLiteral("_parent")).getSQl(), QStringLiteral("\"_parent\" IS NULL"));
}

void sqlbuilder_unit_test::test_clause_composition()
{
    QCOMPARE((OP::EQ(QStringLiteral("a"), 1) && OP::EQ(QStringLiteral("b"), 2)).getSQl(),
             QStringLiteral("(\"a\" = '1') AND (\"b\" = '2')"));
    QCOMPARE((OP::EQ(QStringLiteral("a"), 1) || OP::EQ(QStringLiteral("b"), 2)).getSQl(),
             QStringLiteral("(\"a\" = '1') OR (\"b\" = '2')"));
    QCOMPARE((!OP::EQ(QStringLiteral("a"), 1)).getSQl(), QStringLiteral("NOT (\"a\" = '1')"));
    QCOMPARE(((OP::EQ(QStringLiteral("a"), 1) && OP::EQ(QStringLiteral("b"), 2)) || OP::EQ(QStringLiteral("c"), 3)).getSQl(),
             QStringLiteral("((\"a\" = '1') AND (\"b\" = '2')) OR (\"c\" = '3')"));
}

void sqlbuilder_unit_test::test_join_order_enum_rendering()
{
    // Selector relies on Q_ENUM metatype rendering to spell JOIN/ORDER BY keywords
    QCOMPARE(QVariant::fromValue(Join::INNER).toString(), QStringLiteral("INNER"));
    QCOMPARE(QVariant::fromValue(Join::LEFT).toString(), QStringLiteral("LEFT"));
    QCOMPARE(QVariant::fromValue(Join::RIGHT).toString(), QStringLiteral("RIGHT"));
    QCOMPARE(QVariant::fromValue(Join::CROSS).toString(), QStringLiteral("CROSS"));
    QCOMPARE(QVariant::fromValue(Order::ASC).toString(), QStringLiteral("ASC"));
    QCOMPARE(QVariant::fromValue(Order::DESC).toString(), QStringLiteral("DESC"));
}

/***************************************************************************************/

void sqlbuilder_unit_test::test_query_metadata()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);
    QCOMPARE(query.tableName(), TARGET_TABLE);
    QCOMPARE(query.primaryKeyName(), QStringLiteral("_id"));
    QCOMPARE(query.columnNames(),
             QStringList() << "_id" << "_otype" << "_parent" << "guid" << "name" << "descr");

    Query missing(QStringLiteral("no_such_table"));
    QVERIFY(missing.columnNames().isEmpty());
    // missing table does not throw at construction; errors surface on execution
    QVERIFY(!missing.hasError());
}

void sqlbuilder_unit_test::test_raw_sql()
{
    SKIP_WITHOUT_SQLITE();

    Query query;
    QSqlQuery raw = query.performSQL(QStringLiteral("SELECT _id, name FROM some_object LIMIT 3;"));
    QVERIFY(!query.hasError());

    int rows = 0;
    while (raw.next())
    {
        QVERIFY(raw.value(QStringLiteral("_id")).isValid());
        ++rows;
    }
    QCOMPARE(rows, 3);
}

void sqlbuilder_unit_test::test_select_basic()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);
    const auto result = query.select(QStringList() << "_id" << "name")
                                .orderBy(QStringLiteral("_id"), Order::DESC)
                                .limit(3)
                                .offset(1)
                                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 4);
    QCOMPARE(result.first().toMap()[QStringLiteral("name")].toString(), QStringLiteral("NULL_PARENT"));
}

void sqlbuilder_unit_test::test_select_star()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    const auto result = query.select()
                                .orderBy(QStringLiteral("_id"), Order::ASC)
                                .limit(5)
                                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 5);
    QCOMPARE(result.first().toMap().count(), 6);

    const auto star = query.select({QStringLiteral("*")})
                                .orderBy(QStringLiteral("_id"), Order::ASC)
                                .limit(5)
                                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(star.count(), 5);
    QCOMPARE(star.first().toMap().count(), 6);
}

void sqlbuilder_unit_test::test_where_operations()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    auto result = query.select({QStringLiteral("_id")}).where(OP::EQ(QStringLiteral("_otype"), 42)).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 2);

    result = query.select({QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("_otype"), 42) && OP::LT(QStringLiteral("_id"), 2))
                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 1);

    result = query.select({QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("_otype"), 42) || OP::EQ(QStringLiteral("_otype"), 999))
                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 3);

    result = query.select({QStringLiteral("_id")})
                .where(!OP::EQ(QStringLiteral("_otype"), 42))
                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 3);

    result = query.select({QStringLiteral("_id")})
                .where(OP::IN(QStringLiteral("_id"), QVariantList {2, 31}))
                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 2);

    // quoting survives the whole path: string with quotes round-trips
    result = query.select({QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("O'Brien")))
                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 5);

    result = query.select({QStringLiteral("_id")})
                .where(OP::EQ(QStringLiteral("name"), QStringLiteral("NULL_PARENT")) && OP::IS_NULL(QStringLiteral("_parent")))
                .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
}

void sqlbuilder_unit_test::test_select_functions()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    auto result = query.select({QStringLiteral("COUNT(*) as lol")}).perform();
    QVERIFY(!query.hasError());
    QVERIFY(!result.isEmpty());
    QCOMPARE(result.first().toMap()[QStringLiteral("lol")].toInt(), 5);

    result = query.select({QStringLiteral("SUM(_id) as strange_sum")}).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.first().toMap()[QStringLiteral("strange_sum")].toInt(), 15);

    result = query.select({QStringLiteral("MAX(_id) as max_id")}).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.first().toMap()[QStringLiteral("max_id")].toInt(), 5);
}

void sqlbuilder_unit_test::test_insert_returning()
{
    SKIP_WITHOUT_RETURNING();

    Query query(TARGET_TABLE);

    const auto ids = query.insert({QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                        .values({42, QStringLiteral("LOL"), QStringLiteral("TEST")})
                        .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(ids.count(), 1);
    QVERIFY(ids.first() > 0);

    auto inserted = query.select({QStringLiteral("name")}).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TEST"))).perform();
    QCOMPARE(inserted.count(), 1);

    const auto multi = query.insert({QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                        .values({42, QStringLiteral("LOL66"), QStringLiteral("TEST66")})
                        .values({66, QStringLiteral("LOL77"), QStringLiteral("TEST77")})
                        .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(multi.count(), 2);

    const auto quoted = query.insert({QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                        .values({123, QStringLiteral("GUID_&&%$%$#$_GUID_"), QStringLiteral("TO_DELETE")})
                        .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(quoted.count(), 1);

    const auto check = query.select({QStringLiteral("name")}).where(OP::EQ(QStringLiteral("name"), QStringLiteral("TO_DELETE"))).perform();
    QCOMPARE(check.count(), 1);

    const bool removed = query.delete_(OP::EQ(QStringLiteral("_id"), quoted.first())).perform();
    QVERIFY(removed);
}

void sqlbuilder_unit_test::test_insert_wrong_usage()
{
    SKIP_WITHOUT_RETURNING();

    Query query(TARGET_TABLE);

    query.insert({QStringLiteral("_otype"), QStringLiteral("name"), QStringLiteral("guid")})
        .values({42, QStringLiteral("HELLO"), QStringLiteral("WORLD"), QStringLiteral("OOPS"), QStringLiteral("EXTRA"), QStringLiteral("DATA")})
        .perform();
    QVERIFY(query.hasError());

    query.insert({QStringLiteral("_otype"), QStringLiteral("name"), QStringLiteral("guid")})
        .values({42, QStringLiteral("OH_I_FORGOT_TO_ADD_MORE_DATA")})
        .perform();
    QVERIFY(query.hasError());
}

void sqlbuilder_unit_test::test_insert_in_transaction()
{
    SKIP_WITHOUT_RETURNING();

    Query query(TARGET_TABLE);

    const bool ok = query.transact([&]{
        const auto ids = query.insert({QStringLiteral("_otype"), QStringLiteral("guid"), QStringLiteral("name")})
                            .values({33, QStringLiteral("GUID_TRXINS"), QStringLiteral("TRX_INSERT")})
                            .values({33, QStringLiteral("GUID_TRXINS2"), QStringLiteral("TRX_INSERT")})
                            .perform();
        QVERIFY(ids.count() == 2);
        QVERIFY(!query.hasError());
    });
    QVERIFY(ok);

    const auto check = query.select().where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_INSERT"))).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(check.count(), 2);
}

void sqlbuilder_unit_test::test_update()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    const bool ok = query.update({{QStringLiteral("descr"), QStringLiteral("UPDATED")}})
                        .where(OP::EQ(QStringLiteral("_id"), 2))
                        .perform();
    QVERIFY(ok);
    QVERIFY(!query.hasError());

    const auto result = query.select({QStringLiteral("descr")}).where(OP::EQ(QStringLiteral("_id"), 2)).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.first().toMap()[QStringLiteral("descr")].toString(), QStringLiteral("UPDATED"));

    const bool noMatch = query.update({{QStringLiteral("descr"), QStringLiteral("NOPE")}})
                            .where(OP::EQ(QStringLiteral("_id"), -11))
                            .perform();
    QVERIFY(!noMatch);
    QVERIFY(!query.hasError());
}

void sqlbuilder_unit_test::test_delete()
{
    SKIP_WITHOUT_SQLITE();

    QVERIFY(exec(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                "(7, 'GUID_DEL', 'TO_DELETE_RAW')")));

    Query query(TARGET_TABLE);

    const auto victim = query.select({QStringLiteral("_id")})
                            .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TO_DELETE_RAW")))
                            .perform();
    QVERIFY(!query.hasError());
    QCOMPARE(victim.count(), 1);
    const int victimId = victim.first().toMap()[QStringLiteral("_id")].toInt();

    const bool ok = query.delete_(OP::EQ(QStringLiteral("_id"), victimId)).perform();
    QVERIFY(ok);
    QVERIFY(!query.hasError());

    const auto check = query.select({QStringLiteral("_id")})
                            .where(OP::EQ(QStringLiteral("name"), QStringLiteral("TO_DELETE_RAW")))
                            .perform();
    QVERIFY(!query.hasError());
    QVERIFY(check.isEmpty());

    const bool noMatch = query.delete_(OP::EQ(QStringLiteral("_id"), -11)).perform();
    QVERIFY(!noMatch);
    QVERIFY(!query.hasError());
}

void sqlbuilder_unit_test::test_transaction_commit()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    const bool ok = query.transact([&]{
        query.performSQL(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(55, 'GUID_TR1', 'TRX_COMMIT')"));
        QVERIFY(!query.hasError());
    });
    QVERIFY(ok);
    QVERIFY(!query.hasError());

    const auto check = query.select().where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_COMMIT"))).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(check.count(), 1);
}

void sqlbuilder_unit_test::test_transaction_rollback()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    // SQLite treats an unknown double-quoted identifier in a WHERE clause as
    // a string literal instead of an error (double-quoted string misfeature),
    // so a NOT NULL violation is used to force a failing statement here;
    // the unknown-column error path is covered by the PostgreSQL integration suite
    const bool ok = query.transact([&]{
        query.performSQL(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(56, 'GUID_TR2', 'TRX_ROLLBACK')"));
        QVERIFY(!query.hasError());

        query.performSQL(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(57, NULL, 'TRX_ROLLBACK_BAD')"));
        QVERIFY(query.hasError());
    });
    QVERIFY(!ok);

    const auto check = query.select().where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_ROLLBACK"))).perform();
    QVERIFY(!query.hasError());
    QVERIFY(check.isEmpty());
}

void sqlbuilder_unit_test::test_nested_transaction()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    bool nestedOk = true;
    const bool ok = query.transact([&]{
        query.performSQL(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                        "(57, 'GUID_TR3', 'TRX_OUTER')"));
        QVERIFY(!query.hasError());

        nestedOk = query.transact([&]{
            query.performSQL(QStringLiteral("INSERT INTO some_object (_otype, guid, name) VALUES "
                                            "(58, 'GUID_TR4', 'TRX_INNER')"));
        });
    });
    QVERIFY(ok);

    // QSQLITE rejects a nested BEGIN, so the inner transact reports failure and
    // its body never runs; on PostgreSQL the legacy suite observes warning + success
    QCOMPARE(nestedOk, false);

    const auto outer = query.select().where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_OUTER"))).perform();
    QVERIFY(!query.hasError());
    QCOMPARE(outer.count(), 1);

    const auto inner = query.select().where(OP::EQ(QStringLiteral("name"), QStringLiteral("TRX_INNER"))).perform();
    QVERIFY(!query.hasError());
    QVERIFY(inner.isEmpty());
}

void sqlbuilder_unit_test::test_join()
{
    SKIP_WITHOUT_SQLITE();

    Query query(SECOND_TABLE);

    // ORDER BY uses an unambiguous column: SQLite resolves ORDER BY against
    // the source tables (both have _id), PostgreSQL against output columns
    const auto result = query.select({QStringLiteral("_id"), QStringLiteral("some_text"), QStringLiteral("name"), QStringLiteral("guid")})
                            .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id")}, Join::INNER)
                            .orderBy(QStringLiteral("some_text"), Order::ASC)
                            .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 1);
    QCOMPARE(result.first().toMap()[QStringLiteral("some_text")].toString(), QStringLiteral("OT_1"));
    QCOMPARE(result.first().toMap()[QStringLiteral("name")].toString(), QStringLiteral("NAME_1"));

    // unknown qualified join column is reported as an error by both SQLite
    // and PostgreSQL
    const auto broken = query.select({QStringLiteral("some_text"), QStringLiteral("name")})
                            .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id_OOOPS")}, Join::INNER)
                            .perform();
    QVERIFY(query.hasError());
    QVERIFY(broken.isEmpty());
}

void sqlbuilder_unit_test::test_join_disambiguation()
{
    SKIP_WITHOUT_SQLITE();

    Query query(SECOND_TABLE);

    // ambiguous "_id" resolves to the target table by default
    auto result = query.select({QStringLiteral("_id"), QStringLiteral("some_text"), QStringLiteral("name")})
                        .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id")}, Join::INNER)
                        .orderBy(QStringLiteral("some_text"), Order::ASC)
                        .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 1);

    // resolveDisambigToOther: "_id" resolves to the joined table
    result = query.select({QStringLiteral("_id"), QStringLiteral("some_text"), QStringLiteral("name")})
                .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id")}, Join::INNER, true)
                .where(OP::IN(QStringLiteral("_id"), QVariantList {1, 2}))
                .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    const int firstId = result.first().toMap()[QStringLiteral("_id")].toInt();
    QVERIFY(firstId == 1 || firstId == 2);
}

void sqlbuilder_unit_test::test_multiple_joins()
{
    SKIP_WITHOUT_SQLITE();

    Query query(SECOND_TABLE);

    auto result = query.select({QStringLiteral("_id"), QStringLiteral("some_text"), QStringLiteral("name"),
                                QStringLiteral("guid"), QStringLiteral("some_date")})
                        .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id")}, Join::INNER)
                        .join(THIRD_TABLE, {QStringLiteral("date_fkey"), QStringLiteral("_id")}, Join::INNER)
                        .where(OP::IN(QStringLiteral("_id"), QVariantList {1, 2, 3}))
                        .orderBy(QStringLiteral("some_text"), Order::ASC)
                        .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 1);
    QCOMPARE(result.first().toMap()[QStringLiteral("some_date")].toString(), QStringLiteral("2026-01-01"));

    // select() with no fields expands to all target table columns
    result = query.select()
                .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id")}, Join::INNER)
                .join(THIRD_TABLE, {QStringLiteral("date_fkey"), QStringLiteral("_id")}, Join::INNER)
                .where(OP::IN(QStringLiteral("_id"), QVariantList {1, 2, 3}))
                .orderBy(QStringLiteral("some_text"), Order::ASC)
                .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);

    // disambiguation to the first joined table (legacy documented behavior)
    result = query.select()
                .join(TARGET_TABLE, {QStringLiteral("some_fkey"), QStringLiteral("_id")}, Join::INNER, true)
                .join(THIRD_TABLE, {QStringLiteral("date_fkey"), QStringLiteral("_id")}, Join::INNER)
                .where(OP::IN(QStringLiteral("_id"), QVariantList {1, 2}))
                .orderBy(QStringLiteral("some_text"), Order::ASC)
                .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(result.count(), 3);
    QCOMPARE(result.first().toMap()[QStringLiteral("_id")].toInt(), 1);
}

void sqlbuilder_unit_test::test_error_reporting()
{
    SKIP_WITHOUT_SQLITE();

    // SQLite specifics: unknown double-quoted identifiers in WHERE/ON are
    // treated as string literals (no error), while missing tables, unknown
    // SET columns and arity mismatches are reported; PostgreSQL error
    // semantics for the string-literal cases are asserted by the opt-in
    // integration suite
    Query noQuery(QStringLiteral("no_table"));

    noQuery.select().perform();
    QVERIFY(noQuery.lastError().isValid());

    noQuery.select().join(QStringLiteral("fuu"), {QStringLiteral("lsodf"), QStringLiteral("idd")}, Join::CROSS).perform();
    QVERIFY(noQuery.lastError().isValid());

    noQuery.insert({QStringLiteral("lol")}).values({112, 3333}).perform();
    QVERIFY(noQuery.lastError().isValid());

    noQuery.delete_(OP::GE(QStringLiteral("dfdf"), 33333)).perform();
    QVERIFY(noQuery.lastError().isValid());

    noQuery.update({{QStringLiteral("asdf"), QStringLiteral("asfasf")}}).perform();
    QVERIFY(noQuery.lastError().isValid());

    Query query(TARGET_TABLE);

    query.select().where(OP::EQ(QStringLiteral("fuubar"), QStringLiteral("sOmEcRaZy_sTuFf"))).perform();
    QVERIFY(!query.lastError().isValid());

    query.select({QStringLiteral("_id")}).limit(1).perform();
    QVERIFY(!query.lastError().isValid());

    query.select({QStringLiteral("_id")})
        .join(QStringLiteral("no_table"), {QStringLiteral("_otype"), QStringLiteral("asdfaf")}, Join::LEFT)
        .limit(1)
        .perform();
    QVERIFY(query.lastError().isValid());

    query.delete_(OP::EQ(QStringLiteral("sdfgsdg"), 3333)).perform();
    QVERIFY(!query.lastError().isValid());

    const bool noRows = query.delete_(OP::EQ(QStringLiteral("_id"), -11)).perform();
    QVERIFY(!noRows);
    QVERIFY(!query.lastError().isValid());

    query.insert({QStringLiteral("olol")}).values({QStringLiteral("FUUUU")}).perform();
    QVERIFY(query.lastError().isValid());

    query.update({{QStringLiteral("sdsdg"), 33}, {QStringLiteral("hdfdfh"), QStringLiteral("asfasf")}}).perform();
    QVERIFY2(query.lastError().isValid(), qPrintable(query.lastError().text()));

    query.update({{QStringLiteral("sdsdg"), 33}, {QStringLiteral("hdfdfh"), QStringLiteral("asfasf")}})
        .where(OP::GT(QStringLiteral("_id"), 100))
        .perform();
    QVERIFY2(query.lastError().isValid(), qPrintable(query.lastError().text()));
}

void sqlbuilder_unit_test::test_column_getter()
{
    SKIP_WITHOUT_SQLITE();

    Query query(TARGET_TABLE);

    const QStringList columns = query.tableColumnNames(SECOND_TABLE);
    QCOMPARE(columns.count(), 4);
    QVERIFY(columns.contains(QStringLiteral("some_text")));
    QVERIFY(columns.contains(QStringLiteral("some_fkey")));
}

QTEST_MAIN(sqlbuilder_unit_test)

#include "tst_unit.moc"
