#include <QtTest>

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QSqlError>
#include <QJsonDocument>
#include <QDebug>
#include <QUuid>

#include <utility>
#include <optional>

#include "Config.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"
#include "Selector.h"
#include "Inserter.h"
#include "Deleter.h"
#include "Updater.h"

class builder_test : public QObject
{
    Q_OBJECT

public:
    builder_test()
        : m_showDebug(true)
        , TARGET_TABLE("some_object")
        , SECOND_TABLE("other_table")
        , THIRD_TABLE("third_table")
    {}

    ~builder_test()
    {}

private slots:
    void initTestCase();
    void cleanupTestCase();

    void test_insert_sql();

    void test_raw_sql();
    void test_prepared_execution();
    void test_prepared_crud();
    void test_select_basic();
    void test_star_selection();

    void test_simple_where();
    void test_comlex_where();

    void test_is_null();

    void test_delete_simple();
    void test_insert_delete();

    void test_error_reporting();
    void test_insert_wrong_usage();

    void test_update_simple();
    void test_full_cycle();

    void test_transcations();
    void test_nested_transactions();
    void test_column_getter();
    void test_select_functions();

    void test_join();
    void test_join_complex();
    void test_multiple_joins();
    void test_native_name_resolution();

    void test_injected_connection();

private:
    bool            m_showDebug;
    bool            m_settingsPresent {false};
    QString         m_witnessTable;
    QString         m_witnessValue;

    // target of the verified setup connection, kept for tests that open
    // connections of their own
    QString         m_pgHost;
    int             m_pgPort {0};
    QString         m_pgDbName;
    QString         m_pgUser;
    QString         m_pgPassword;

    const QString   TARGET_TABLE;
    const QString   SECOND_TABLE;
    const QString   THIRD_TABLE; // used 4 multi-joins
};

void builder_test::initTestCase()
{
    /* Fail-closed opt-in: the suite runs only against a dedicated, FRESH
       (empty) PostgreSQL database whose name starts with "qsqlbuilder".
       Connection settings come from environment variables; there are no
       defaults that could silently hit a real database. Any connection or
       setup problem fails the suite instead of being logged and ignored,
       and the fixture only touches tables it has just created itself. */

    const QString pgDriver   {qEnvironmentVariable("QSQLBUILDER_TEST_PGDRIVER")};
    const QString pgHost     {qEnvironmentVariable("QSQLBUILDER_TEST_PGHOST")};
    const QString pgPortStr  {qEnvironmentVariable("QSQLBUILDER_TEST_PGPORT")};
    const QString pgDbName   {qEnvironmentVariable("QSQLBUILDER_TEST_PGDB")};
    const QString pgUser     {qEnvironmentVariable("QSQLBUILDER_TEST_PGUSER")};
    const QString pgPassword {qEnvironmentVariable("QSQLBUILDER_TEST_PGPASSWORD")};

    if (pgHost.isEmpty() || pgDbName.isEmpty() || pgUser.isEmpty())
    {
        QSKIP("Integration tests are opt-in: set QSQLBUILDER_TEST_PGHOST, QSQLBUILDER_TEST_PGDB and "
              "QSQLBUILDER_TEST_PGUSER (plus optionally QSQLBUILDER_TEST_PGPASSWORD and "
              "QSQLBUILDER_TEST_PGPORT) pointing at a dedicated, EMPTY throwaway PostgreSQL database "
              "named qsqlbuilder* (e.g. qsqlbuilder_test). The suite verifies a fresh target, creates "
              "its own tables and drops them afterwards.");
        return;
    }

    QVERIFY2(pgDbName.startsWith(QStringLiteral("qsqlbuilder"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("QSQLBUILDER_TEST_PGDB must be a dedicated disposable database "
                                       "named qsqlbuilder* (got '%1')").arg(pgDbName)));
    QVERIFY2(pgDriver.isEmpty() || pgDriver == QStringLiteral("QPSQL"),
             "Only the QPSQL driver is supported by this suite");

    int pgPort {0};
    if (!pgPortStr.isEmpty())
    {
        bool portOk {false};
        pgPort = pgPortStr.toInt(&portOk);
        QVERIFY2(portOk && pgPort > 0 && pgPort < 65536,
                 "QSQLBUILDER_TEST_PGPORT must be a valid TCP port number");
    }

    m_pgHost = pgHost;
    m_pgPort = pgPort;
    m_pgDbName = pgDbName;
    m_pgUser = pgUser;
    m_pgPassword = pgPassword;

    QString setupError;
    {
        const QString CONN_NAME {"LOL_TEST"};
        {
            QSqlDatabase conn = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), CONN_NAME);
            conn.setHostName(pgHost);
            if (pgPort > 0)
                conn.setPort(pgPort);
            conn.setDatabaseName(pgDbName);
            conn.setUserName(pgUser);
            conn.setPassword(pgPassword);

            if (!conn.open())
            {
                setupError = QStringLiteral("connection to the test PostgreSQL server failed: %1")
                                        .arg(conn.lastError().text());
            }
            else
            {
                // the target must be fresh: no pre-existing tables are reused
                for (const QString& table : {TARGET_TABLE, SECOND_TABLE, THIRD_TABLE})
                {
                    if (conn.tables().contains(table))
                    {
                        setupError = QStringLiteral("target database is not fresh: table '%1' already exists, "
                                                    "refusing to touch it (drop the tables or recreate the "
                                                    "disposable database)").arg(table);
                        break;
                    }
                }

                if (setupError.isEmpty())
                {
                    QSqlQuery query(conn);

                    const QString createSQL = QString("CREATE TABLE %1 \
                                                      ( \
                                                          _id serial NOT NULL, \
                                                          _otype integer NOT NULL, \
                                                          _parent integer, \
                                                          guid text NOT NULL, \
                                                          name text NOT NULL, \
                                                          descr text, \
                                                          CONSTRAINT some_object_pkey PRIMARY KEY (_id) \
                                                      );").arg(TARGET_TABLE);
                    if (!query.exec(createSQL))
                        setupError = QStringLiteral("table1 creation failed: %1").arg(query.lastError().text());

                    const QString createThirdSql = QString("CREATE TABLE %1 \
                                                            ( \
                                                                _id serial NOT NULL, \
                                                                some_date date NOT NULL DEFAULT CURRENT_DATE, \
                                                                CONSTRAINT third_table_pkey PRIMARY KEY (_id) \
                                                            )").arg(THIRD_TABLE);
                    if (setupError.isEmpty() && !query.exec(createThirdSql))
                        setupError = QStringLiteral("table3 creation failed: %1").arg(query.lastError().text());

                    const QString createSecondSql = QString("CREATE TABLE %1 \
                                                            ( \
                                                                _id serial NOT NULL, \
                                                                some_text text NOT NULL, \
                                                                some_fkey integer NOT NULL , \
                                                                date_fkey integer, \
                                                                CONSTRAINT other_table_pkey PRIMARY KEY (_id), \
                                                                CONSTRAINT other_table__some_fkey_fkey FOREIGN KEY (some_fkey) \
                                                                REFERENCES some_object (_id) MATCH SIMPLE \
                                                                ON UPDATE CASCADE \
                                                                ON DELETE CASCADE, \
                                                                CONSTRAINT other_table__date_fkey_fkey FOREIGN KEY (date_fkey) \
                                                                REFERENCES third_table (_id) MATCH SIMPLE \
                                                                ON UPDATE CASCADE \
                                                                ON DELETE SET NULL \
                                                            )").arg(SECOND_TABLE);
                    if (setupError.isEmpty() && !query.exec(createSecondSql))
                        setupError = QStringLiteral("table2 creation failed: %1").arg(query.lastError().text());

                    if (setupError.isEmpty())
                    {
                        // per-run witness: a library connection must read
                        // this row back before any test runs, which proves it
                        // reaches the very server and database the fixture
                        // just wrote to (a name/port match alone cannot
                        // distinguish e.g. two containers with the same
                        // internal port)
                        m_witnessTable = QStringLiteral("qsqlb_witness_%1")
                                            .arg(QUuid::createUuid().toString(QUuid::Id128));
                        m_witnessValue = QUuid::createUuid().toString(QUuid::Id128);

                        QSqlQuery witness(conn);
                        if (!witness.exec(QString("CREATE TABLE %1 (marker text);").arg(m_witnessTable))
                                || !witness.exec(QString("INSERT INTO %1 (marker) VALUES ('%2');")
                                                     .arg(m_witnessTable, m_witnessValue)))
                        {
                            setupError = QStringLiteral("witness creation failed: %1")
                                                    .arg(witness.lastError().text());
                        }
                    }
                }
            }
        }
        QSqlDatabase::removeDatabase(CONN_NAME);
    }
    QVERIFY2(setupError.isEmpty(), qPrintable(setupError));

    // configure the library: every Config-based Query opens its own connection
    // from these parameters; the port must reach it too, otherwise setup and
    // tests could talk to different servers
    Config::setConnectionParams(QStringLiteral("QPSQL"), pgHost, pgDbName, pgUser, pgPassword);
    if (pgPort > 0)
        Config::setConnectionPort(pgPort);
    Query::setQueryLoggingEnabled(true);

    // verify that a library connection (the same Config is used by every
    // Query below) reaches the same server and database as the verified setup
    // connection, before anything runs through it
    {
        Query identityQuery;
        QSqlQuery identity = identityQuery.performSQL(
                    QStringLiteral("SELECT current_database()"));
        QVERIFY2(!identityQuery.hasError() && identity.next(),
                 qPrintable(QStringLiteral("library connection failed: %1")
                                .arg(identityQuery.lastError().text())));
        QVERIFY2(identity.value(0).toString() == pgDbName,
                 "the library connection reached a different database than the verified "
                 "setup connection");

        Query witnessQuery;
        QSqlQuery witness = witnessQuery.performSQL(
                    QString("SELECT marker FROM %1;").arg(m_witnessTable));
        QVERIFY2(!witnessQuery.hasError() && witness.next()
                     && witness.value(0).toString() == m_witnessValue,
                 "the library connection does not see the fixture witness row: it reached "
                 "a different PostgreSQL server or database than the verified setup "
                 "connection (check QSQLBUILDER_TEST_PGPORT)");
    }

    m_settingsPresent = true;
    qInfo() << "sample tables prepared on a verified disposable target";
}

void builder_test::cleanupTestCase()
{
    if (!m_settingsPresent)
        return;

    /* The suite owns every table it drops (they were verified as absent in
       initTestCase), and the target is a dedicated disposable database.
       Plain DROP, no CASCADE: anything outside the suite referencing these
       tables fails the cleanup loudly instead of being silently removed. */
    Query query;
    for (const QString& table : {SECOND_TABLE, THIRD_TABLE, TARGET_TABLE, m_witnessTable})
    {
        query.performSQL(QString("DROP TABLE IF EXISTS %1;").arg(table));
        QVERIFY2(!query.hasError(),
                 qPrintable(QString("cleanup failed for %1: %2").arg(table, query.lastError().text())));
    }
}

void builder_test::test_insert_sql()
{
    auto res = Query(TARGET_TABLE)
            .insert({"_otype", "guid", "name"})
            .values({42, "LOL", "TEST"})
            .perform();

    auto resMulti = Query(TARGET_TABLE)
            .insert({"_otype", "guid", "name"})
            .values({42, "LOL", "TEST"})
            .values({66, "LOL66", "TEST66"})
            .values({77, "LOL77", "TEST77"})
            .perform();

    if (m_showDebug)
    {
        qInfo() << "One insert: " << res;
        qInfo() << "Multi insert: " << resMulti;
    }

    auto query = Query(TARGET_TABLE);
    query.transact([&]{
        for(int i=0; i < 30; ++i)
        {
            query
                .insert({"_otype", "guid", "name"})
                .values({ 20 * rand() / RAND_MAX, QUuid::createUuid().toString(), QString("RND %1").arg(i + 1)})
                .perform();
        }
    });
}

void builder_test::test_raw_sql()
{
    Query query;
    QSqlQuery q = query.performSQL(QString("SELECT _id, name FROM %1 LIMIT 3;").arg(TARGET_TABLE));

    if (m_showDebug)
    {
        while(q.next())
            qInfo() << q.value("_id") << "\t" << q.value("name");
    }

    Q_ASSERT(q.numRowsAffected() > 0);
}

void builder_test::test_prepared_execution()
{
    using namespace QSqlBuilderInternal;

    auto context = QueryContext::owned();
    const auto setup = context->performSQL(QStringLiteral(
        "CREATE TEMP TABLE qsqlb_prepared_sample (id BIGINT PRIMARY KEY, label TEXT, payload BYTEA, note TEXT)"));
    QVERIFY2(setup.isActive(), qPrintable(context->m_lastError.text()));

    const qlonglong id = 5000000000;
    const auto label = QStringLiteral("  O'Brien ? :name \u0416  ");
    const auto payload = QByteArray::fromHex("004100ff");
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QVariant note(QMetaType::fromType<QString>());
#else
    const QVariant note(QVariant::String);
#endif

    auto insert = SqlFragment::trustedSyntax(QStringLiteral("INSERT INTO qsqlb_prepared_sample VALUES ("));
    insert.append(SqlFragment::value(QVariant::fromValue(id)))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(label))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(payload))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(note))
          .append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    const auto compiledInsert = insert.compile();
    const auto inserted = context->performCompiled(compiledInsert);
    QVERIFY2(inserted.status == PreparedResult::Status::Success, qPrintable(inserted.error.text()));
    QCOMPARE(inserted.rowsAffected, 1);

    const auto duplicate = context->performCompiled(compiledInsert);
    QCOMPARE(duplicate.status, PreparedResult::Status::ExecError);
    QCOMPARE(duplicate.error.nativeErrorCode(), QStringLiteral("23505"));

    auto select = SqlFragment::trustedSyntax(QStringLiteral(
        "SELECT id, label, payload, note, current_setting('server_version') "
        "FROM qsqlb_prepared_sample WHERE id = "));
    select.append(SqlFragment::value(QVariant::fromValue(id)));
    const auto result = context->performCompiled(select.compile());
    QVERIFY2(result.status == PreparedResult::Status::Success, qPrintable(result.error.text()));
    QCOMPARE(result.rows.size(), 1);
    const auto& row = result.rows.constFirst();
    QCOMPARE(row.size(), 5);
    QCOMPARE(row.at(0).toLongLong(), id);
    QCOMPARE(row.at(1).toString(), label);
    QCOMPARE(row.at(2).toByteArray(), payload);
    QVERIFY(row.at(3).isNull());
    qInfo() << "PostgreSQL server version" << row.at(4).toString();
}

void builder_test::test_prepared_crud()
{
    const auto table = QStringLiteral("crud_types");
    Query query(table, QStringLiteral("id"));
    QVERIFY2(query.performSQL(QStringLiteral(
        "CREATE TEMP TABLE crud_types (id INTEGER PRIMARY KEY, label TEXT, payload BYTEA, "
        "day DATE, amount BIGINT, note TEXT)")).isActive(), qPrintable(query.lastError().text()));

    const auto label = QStringLiteral("  O'Brien ? :name \u0416  ");
    const auto day = QDate(2026, 12, 20);
    const auto bytes = QByteArray::fromHex("004100ff");
    const auto amount = QVariant::fromValue(qlonglong{5000000000});
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QVariant null(QMetaType::fromType<QString>());
#else
    const QVariant null(QVariant::String);
#endif

    const QStringList fields{"id", "label", "payload", "day", "amount", "note"};
    auto insert = query.insert(fields)
        .values({1, label, bytes, day, amount, null})
        .values({2, QStringLiteral("r.id"), QByteArray("x"), day, amount, QStringLiteral("present")});
    const auto ids = std::move(insert).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(ids, (QList<int>{1, 2}));

    const auto rows = query.select(fields)
        .where(OP::EQ("label", label) && (OP::IS_NULL("note") || OP::EQ("label", QStringLiteral("r.id"))))
        .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    const auto row = rows.constFirst().toMap();
    QCOMPARE(row.value("label").toString(), label);
    QCOMPARE(row.value("payload").toByteArray(), bytes);
    QCOMPARE(row.value("day").toDate(), day);
    QCOMPARE(row.value("amount").toLongLong(), amount.toLongLong());
    QVERIFY(row.value("note").isNull());

    const auto replacement = QByteArray::fromHex("ff0000ab");
    QVERIFY2(query.update({{"payload", replacement}})
                 .where(OP::EQ("label", QStringLiteral("r.id")))
                 .perform(), qPrintable(query.lastError().text()));
    const auto updated = query.select({"payload"}).where(OP::EQ("id", 2)).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(updated.size(), 1);
    QCOMPARE(updated.constFirst().toMap().value("payload").toByteArray(), replacement);

    QVERIFY(!query.delete_(OP::IN("id", {})).perform());
    QVERIFY(!query.hasError());
    QVERIFY2(query.delete_(OP::EQ("payload", bytes)).perform(), qPrintable(query.lastError().text()));
    const auto remaining = query.select({"id"}).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining.constFirst().toMap().value("id").toInt(), 2);
}

void builder_test::test_select_basic()
{
    auto res = Query(TARGET_TABLE).select(QStringList() << "_id" << "name")
                                .orderBy("_id", Order::DESC)
                                .limit(3)
                                .offset(20)
                                .perform();
    Q_ASSERT(res.count() == 3);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);
}

void builder_test::test_star_selection()
{
    auto res = Query(TARGET_TABLE).select()
                                .orderBy("_id", Order::ASC)
                                .limit(5)
                                .perform();
    Q_ASSERT(res.count() == 5);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);

    res = Query(TARGET_TABLE).select({"*"})
                                .orderBy("_id", Order::ASC)
                                .limit(5)
                                .perform();
    Q_ASSERT(res.count() == 5);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);
}

void builder_test::test_simple_where()
{
    auto res = Query(TARGET_TABLE).select(QStringList() << "_id" << "name")
                                .where(OP::EQ("_otype", 2) && (OP::LT("_id", 100) || OP::EQ("guid", "rte")))
                                .perform();
    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);
}

void builder_test::test_comlex_where()
{
    auto res = Query(TARGET_TABLE).select({"_id", "name", "guid"})
            .where(OP::IN("_id", { 2, 31, 25, 10 })).perform();
    qInfo() << QJsonDocument::fromVariant(res);
}

void builder_test::test_is_null()
{
    auto res = Query(TARGET_TABLE)
            .insert({"_otype", "guid", "name"})
            .values({999, "SOME_GUID", "EMPTY_PARENTED"})
            .perform();

    int id = res.first();
    auto check = Query(TARGET_TABLE)
            .select()
            .where(OP::EQ("_id", id) && OP::IS_NULL("_parent"))
            .perform();

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(check);
}

void builder_test::test_delete_simple()
{
    auto target = Query(TARGET_TABLE)
            .select({"_id"})
            .limit(5)
            .orderBy("_id", Order::DESC)
            .perform();
    Q_ASSERT(target.count() == 5);

    QVariantList ids;
    for (const auto& item : target)
        ids << item.toMap()["_id"];

    bool ok = Query(TARGET_TABLE).delete_(OP::IN("_id", ids)).perform();
    Q_ASSERT(ok);
}

void builder_test::test_insert_delete()
{
    auto query = Query(TARGET_TABLE);
    auto id = query
            .insert({"_otype", "name", "guid"})
            .values({123, "GUID_&&%$%$#$_GUID_", "TO_DELETE"})
            .perform();
    Q_ASSERT(id.count() > 0);
    Q_ASSERT(!query.lastError().isValid());

    bool ok = query.delete_(OP::EQ("_id", id.first())).perform();
    Q_ASSERT(ok);
    Q_ASSERT(!query.lastError().isValid());
}

void builder_test::test_error_reporting()
{
    auto no_query = Query("no_table");

    no_query.select().perform();
    Q_ASSERT(no_query.lastError().isValid());

    no_query.select({"*"}).crossJoin(QSqlBuilder::TableRef("fuu")).perform();
    Q_ASSERT(no_query.lastError().isValid());

    no_query.insert({"lol"}).values({112, 3333}).perform();
    Q_ASSERT(no_query.lastError().isValid());

    no_query.delete_(OP::GE("dfdf", 33333)).perform();
    Q_ASSERT(no_query.lastError().isValid());

    no_query.update({{"asdf", "asfasf"}}).perform();
    Q_ASSERT(no_query.lastError().isValid());

    // -----------------------------------------------------

    auto query = Query(TARGET_TABLE);

    query.select().where(OP::EQ("fuubar", "sOmEcRaZy_sTuFf")).perform();
    Q_ASSERT(query.lastError().isValid());

    query.select({"_id"}).limit(1).perform();
    Q_ASSERT(!query.lastError().isValid());

    query.select({"_id"}).join(QSqlBuilder::TableRef(QStringLiteral("no_table")), OP::Clause::trustedSql("1 = 1"),
                                Join::LEFT).limit(1).perform();
    Q_ASSERT(query.lastError().isValid());

    query.delete_(OP::EQ("sdfgsdg", 3333)).perform();
    Q_ASSERT(query.lastError().isValid());

    bool ok = query.delete_(OP::EQ("_id", -11)).perform();
    Q_ASSERT(!ok);
    Q_ASSERT(!query.lastError().isValid());

    query.insert({"olol"}).values({"FUUUU"}).perform();
    Q_ASSERT(query.lastError().isValid());

    // no where(): refused by the library before the server is asked
    query.update({{"sdsdg", 33} , {"hdfdfh", "asfasf"}}).perform();
    Q_ASSERT(query.lastError().isValid());
    Q_ASSERT(query.lastError().type() == QSqlError::StatementError);

    // the same unknown SET column with a WHERE: refused by the server
    query.update({{"sdsdg", 33} , {"hdfdfh", "asfasf"}}).where(OP::GT("_id", 100)).perform();
    Q_ASSERT(query.lastError().isValid());
}

void builder_test::test_insert_wrong_usage()
{
    auto query = Query(TARGET_TABLE);
    query
        .insert({"_otype", "name", "guid"})
        .values({ 42, "HELLO", "WORLD", "OOPS", "EXTRA", "DATA"})
        .perform();
    Q_ASSERT(query.lastError().isValid());

    query
        .insert({"_otype", "name", "guid"})
        .values({ 42, "OH_I_FORGOT_TO_ADD_MORE_DATA"})
        .perform();
    Q_ASSERT(query.lastError().isValid());
}

void builder_test::test_update_simple()
{
    const auto query = Query(TARGET_TABLE);

    auto res = query.select({"_id"}).orderBy("_id", Order::ASC).offset(5).perform();
    int id5 = res[5].toMap()["_id"].toInt();

    bool ok = query
                .update({{"descr", "OLOLOLO"}})
                .where(OP::LE("_id", id5))
                .perform();
    Q_ASSERT(ok);
    Q_ASSERT(!query.lastError().isValid());
}

void builder_test::test_full_cycle()
{
    const auto query = Query(TARGET_TABLE);

    auto ids = query
            .insert({"_otype", "guid", "name"})
            .values({42, QUuid::createUuid().toString(), "CYCLE_TEST1"})
            .values({42, QUuid::createUuid().toString(), "CYCLE_TEST2"})
            .values({42, QUuid::createUuid().toString(), "CYCLE_TEST3"})
            .perform();
    Q_ASSERT(ids.count() == 3);
    Q_ASSERT(!query.hasError());

    QVariantList idData;
    for(const int& id: ids)
        idData << id;

    const QString descr = "THIS_IS_A_DESCRIPTION";
    bool ok = query.update({{"descr", descr}}).where(OP::IN("_id", idData)).perform();
    Q_ASSERT(ok);
    Q_ASSERT(!query.hasError());

    auto data = query.select({"descr"}).where(OP::IN("_id", idData)).perform();
    Q_ASSERT(data.count() == 3);
    Q_ASSERT(!query.hasError());

    for(const auto& val: data)
        Q_ASSERT(val.toMap()["descr"].toString() == descr);

    ok = query.delete_(OP::IN("_id", idData)).perform();
    Q_ASSERT(ok);
    Q_ASSERT(!query.hasError());

    data = query.select({"descr"}).where(OP::IN("_id", idData)).perform();
    Q_ASSERT(data.isEmpty());
    Q_ASSERT(!query.hasError());
}

void builder_test::test_transcations()
{
    auto query = Query(TARGET_TABLE);

    const QString GOOD_NAME {"GOOD_TRANSACTION"};

    bool errorCode = query.transact([&]{
        auto ids = query
                .insert({"_otype", "guid", "name"})
                .values({33, QUuid::createUuid().toString(), GOOD_NAME})
                .values({33, QUuid::createUuid().toString(), GOOD_NAME})
                .perform();

        Q_ASSERT(ids.count() == 2);
        Q_ASSERT(!query.hasError());

        bool d_ok = query.delete_(OP::EQ("_id", ids.first())).perform();
        Q_ASSERT(d_ok);
        Q_ASSERT(!query.hasError());
    });
    Q_ASSERT(errorCode);

    auto check1 = query.select().where(OP::EQ("name", GOOD_NAME)).perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(check1.count() == 1);

    const QString BAD_NAME {"BAD_TRANSACTION"};

    errorCode = query.transact([&]{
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
    Q_ASSERT(!errorCode);

    auto check2 = query.select().where(OP::EQ("name", BAD_NAME)).perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(check2.isEmpty());

    // A failed statement followed by another one: nothing more is sent to the
    // server after the failure, the later statement is refused here with a
    // transaction error naming the original one (left to PostgreSQL, it would
    // fail with "current transaction is aborted" instead). The error reported
    // for the transaction is the original one in both cases.
    QSqlError original;
    const QString HIDDEN_NAME {"HIDDEN_FAILURE"};
    const auto outcome = query.withTransaction([&]{
        query.performSQL(QString("SELECT no_such_column FROM %1;").arg(TARGET_TABLE));
        Q_ASSERT(query.hasError());
        original = query.lastError();

        query.performSQL(QString("INSERT INTO %1 (_otype, guid, name) VALUES (34, 'GUID_TRX', '%2')")
                             .arg(TARGET_TABLE, HIDDEN_NAME));
        Q_ASSERT(query.hasError());
        Q_ASSERT(query.lastError().type() == QSqlError::TransactionError);
        Q_ASSERT(query.lastError().databaseText().contains(original.databaseText()));
    });
    Q_ASSERT(outcome.status == QSqlBuilder::TransactionStatus::RolledBack);
    Q_ASSERT(outcome.error.databaseText() == original.databaseText());
    Q_ASSERT(!outcome.rollbackError.isValid());
    Q_ASSERT(query.lastError().databaseText() == original.databaseText());

    auto check3 = query.select().where(OP::EQ("name", HIDDEN_NAME)).perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(check3.isEmpty());
}

void builder_test::test_nested_transactions()
{
    auto query = Query(TARGET_TABLE);

    const QString GOOD_NAME {"GOOD_TRANSACTION"};

    // Nested transactions are refused on every engine: PostgreSQL would take
    // the inner BEGIN with a warning and let the inner COMMIT commit the outer
    // transaction as well. The inner call reports the refusal, its body never
    // runs and the outer transaction commits on its own.
    query.delete_(OP::EQ("name", GOOD_NAME)).perform();

    std::optional<QSqlBuilder::TransactionResult> nested;
    bool ran = false;
    bool errorCode = query.transact([&]{
        auto ids = query
                .insert({"_otype", "guid", "name"})
                .values({33, QUuid::createUuid().toString(), GOOD_NAME})
                .values({33, QUuid::createUuid().toString(), GOOD_NAME})
                .perform();

        Q_ASSERT(ids.count() == 2);
        Q_ASSERT(!query.hasError());

        bool d_ok = query.delete_(OP::EQ("_id", ids.first())).perform();
        Q_ASSERT(d_ok);
        Q_ASSERT(!query.hasError());

        nested = query.withTransaction([&]{
            ran = true;
            query
                .insert({"_otype", "guid", "name"})
                .values({33, QUuid::createUuid().toString(), GOOD_NAME})
                .perform();
        });
        Q_ASSERT(!ran);
    });
    Q_ASSERT(errorCode);
    Q_ASSERT(nested.has_value());
    Q_ASSERT(nested->status == QSqlBuilder::TransactionStatus::BeginFailed);
    Q_ASSERT(nested->error.isValid());

    auto check1 = query.select().where(OP::EQ("name", GOOD_NAME)).perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(check1.count() == 1);
}

void builder_test::test_column_getter()
{
    auto columns = Query().tableColumnNames(SECOND_TABLE);
    Q_ASSERT(columns.count() == 4);

    if (m_showDebug)
        qInfo() << columns;
}

void builder_test::test_select_functions()
{
    const auto query = Query(TARGET_TABLE);
    const QSqlBuilder::TableRef table(TARGET_TABLE);

    auto res = query.select(table, {QSqlBuilder::RawSql("COUNT(*)").as("lol")}).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(res.size(), 1);
    QVERIFY(res.first().toMap().contains("lol"));

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);

    res = query.select(table, {QSqlBuilder::RawSql("SUM(_id)").as("strange_sum")}).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(res.size(), 1);
    QVERIFY(res.first().toMap().contains("strange_sum"));

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);

    res = query.select(table, {QSqlBuilder::RawSql("MAX(_id)").as("max_id")}).perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(res.size(), 1);
    QVERIFY(res.first().toMap().contains("max_id"));

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);
}

void builder_test::test_join()
{
    using namespace QSqlBuilder;
    const auto query = Query(TARGET_TABLE);
    auto second_query = Query(SECOND_TABLE);

    const QString JOIN_RECORD_NAME {"JOIN_TEST"};
    const QString JOIN_RECORD_DESCR {"JOIN_DESCR"};

    auto ids = query
            .insert({"_otype", "guid", "name", "descr"})
            .values({77, QUuid::createUuid().toString(), JOIN_RECORD_NAME, JOIN_RECORD_DESCR})
            .values({77, QUuid::createUuid().toString(), JOIN_RECORD_NAME, JOIN_RECORD_DESCR})
            .values({77, QUuid::createUuid().toString(), JOIN_RECORD_NAME, JOIN_RECORD_DESCR})
            .perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(ids.count() == 3);

    QList<int> otherIds;
    bool ok = second_query.transact([&]{
        for (const int& id: ids)
        {
            auto res = second_query
                    .insert({"some_text", "some_fkey"})
                    .values({QUuid::createUuid().toString(), id})
                    .perform();
            Q_ASSERT(!res.isEmpty());
            otherIds.append(res.first());
        }
    });
    Q_ASSERT(ok);
    Q_ASSERT(otherIds.count() == 3);

    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto on = entries["some_fkey"] == objects["_id"];

    // names unique among the sources are left to the server, in a string projection too
    auto join_res = second_query
            .select({"some_text", "name", "guid", "descr"})
            .join(objects, on)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(join_res.count() == 3);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(join_res);

    // should fail
    auto lol = second_query
            .select({"some_text", "name"})
            .join(objects, entries["some_fkey"] == objects["_id_OOOPS"])
            .perform();
    Q_ASSERT(second_query.hasError());
    Q_ASSERT(lol.isEmpty());

    // the second table's own _id
    auto other_join_res = second_query
            .select(entries, {entries["_id"], entries["some_text"], objects["name"], objects["guid"], objects["descr"]})
            .join(objects, on)
            .orderBy("_id", Order::ASC)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(other_join_res.count() == 3);

    for(int i=0; i < other_join_res.count(); ++i)
        Q_ASSERT(other_join_res[i].toMap()["_id"].toInt() == otherIds[i]);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(other_join_res);

    // the joined table's _id, same output name
    other_join_res = second_query
            .select(entries, {objects["_id"], entries["some_text"], objects["name"], objects["guid"], objects["descr"]})
            .join(objects, on)
            .orderBy("_id", Order::ASC)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(other_join_res.count() == 3);

    for(int i=0; i < other_join_res.count(); ++i)
        Q_ASSERT(other_join_res[i].toMap()["_id"].toInt() == ids[i]);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(other_join_res);

    // test for inaccurate users
    auto all = second_query
            .select()
            .join(objects, on)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(!all.isEmpty());
    Q_ASSERT(all.count() == 3);
    Q_ASSERT(all.first().toMap().count() == 4);
}

void builder_test::test_join_complex()
{
    using namespace QSqlBuilder;
    const auto query = Query(TARGET_TABLE);
    const auto second_query = Query(SECOND_TABLE);

    const auto insertObject = [&] {
        const auto ids = query
                .insert({"name", "guid", "_otype"})
                .values({"NULL_TEST", "SMTH", 1234})
                .perform();
        Q_ASSERT(!query.hasError());
        Q_ASSERT(ids.count() == 1);
        return ids.first();
    };

    // Both tables count their ids on their own, so on fresh tables the object
    // and the entry can get the same one, which is exactly what has to differ
    // below. The entry is linked to a second object then: its id is the first
    // one plus one, so it cannot equal the entry's.
    QList<int> fixtureObjects {insertObject()};
    const auto entryIds = second_query
            .insert({"some_text", "some_fkey"})
            .values({"OLOLOLOL", fixtureObjects.first()})
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(entryIds.count() == 1);
    const int entryId = entryIds.first();

    if (fixtureObjects.first() == entryId)
    {
        fixtureObjects.append(insertObject());
        Q_ASSERT(fixtureObjects.last() != entryId);
        const bool relinked = second_query
                .update({{"some_fkey", fixtureObjects.last()}})
                .where(OP::EQ("_id", entryId))
                .perform();
        Q_ASSERT(relinked);
        Q_ASSERT(!second_query.hasError());
    }
    const int objectId = fixtureObjects.last();

    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto on = entries["some_fkey"] == objects["_id"];

    // the joined table's _id filtered by the entry's own id finds nothing, the
    // fixture entry included: the two ids differ by construction
    const auto lame_join = second_query
            .select(entries, {objects["_id"], objects["_parent"], entries["some_text"], objects["name"], objects["guid"], objects["descr"]})
            .join(objects, on)
            .where(objects["_id"] == entryId && entries["_id"] == entryId)
            .orderBy("_id", Order::ASC)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(lame_join.isEmpty());

    // the entry's _id finds the fixture entry, with both qualified ids readable
    auto other_join_res = second_query
            .select(entries, {entries["_id"], objects["_id"].as("object_id"), objects["_parent"], entries["some_text"],
                              objects["name"], objects["guid"], objects["descr"]})
            .join(objects, on)
            .where(entries["_id"] == entryId)
            .orderBy("_id", Order::ASC)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(other_join_res.count() == 1);
    Q_ASSERT(other_join_res.first().toMap()["_id"].toInt() == entryId);
    Q_ASSERT(other_join_res.first().toMap()["object_id"].toInt() == objectId);

    // strange order test
    other_join_res = second_query
            .select(entries, {entries["_id"], objects["_id"].as("object_id"), objects["_parent"], entries["some_text"],
                              objects["name"], objects["guid"], objects["descr"]})
            .where(entries["_id"] == entryId)
            .orderBy("_id", Order::ASC)
            .join(objects, on)
            .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(other_join_res.count() == 1);
    Q_ASSERT(other_join_res.first().toMap()["_id"].toInt() == entryId);
    Q_ASSERT(other_join_res.first().toMap()["object_id"].toInt() == objectId);

    // cascade delete test

    QVariantList objectIds;
    for (const int& id: fixtureObjects)
        objectIds << id;
    bool ok = query.delete_(OP::IN("_id", objectIds)).perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(ok);

    auto tst = second_query.select().where(OP::EQ("_id", entryId)).perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(tst.isEmpty());
}

void builder_test::test_multiple_joins()
{
    using namespace QSqlBuilder;
    const auto query = Query(TARGET_TABLE);
    auto second_query = Query(SECOND_TABLE);
    const auto third_query = Query(THIRD_TABLE);

    auto ids = query
            .insert({"_otype", "name", "guid"})
            .values({999, "CRAZY_JOIN_TEST", QUuid::createUuid().toString()})
            .values({999, "CRAZY_JOIN_TEST", QUuid::createUuid().toString()})
            .values({999, "CRAZY_JOIN_TEST", QUuid::createUuid().toString()})
            .values({999, "CRAZY_JOIN_TEST", QUuid::createUuid().toString()})
            .perform();
    Q_ASSERT(!query.hasError());
    Q_ASSERT(ids.count() == 4);

    auto ids3 = third_query
            .insert({"some_date"})
            .values({QDate::currentDate()})
            .values({QDate::currentDate().addDays(3)})
            .values({QDate::currentDate().addDays(-3)})
            .values({QDate::currentDate().addDays(7)})
            .perform();
    Q_ASSERT(!third_query.hasError());
    Q_ASSERT(ids3.count() == 4);

    QList<int> secondIds;
    bool t_ok = second_query.transact([&](){
        for(int i=0; i < 4; ++i)
        {
            auto ids2 = second_query
                    .insert({"some_text", "some_fkey", "date_fkey"})
                    .values({"RECORD_FOR_CRAZY_JOIN_TEST", ids[i], ids3[i]})
                    .perform();
            Q_ASSERT(ids2.count() == 1);
            Q_ASSERT(!second_query.hasError());

            secondIds.append(ids2.first());
        }
    });
    Q_ASSERT(t_ok);
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(secondIds.count() == 4);

    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto dates = TableRef(THIRD_TABLE);

    // --- finally, join test ----

    QVariantList joinIds;
    for(const auto& id: secondIds)
        joinIds << id;

    auto res = second_query
                .select(entries, {entries["_id"], entries["some_text"], objects["name"], objects["guid"], dates["some_date"]})
                .join(objects, entries["some_fkey"] == objects["_id"])
                .join(dates, entries["date_fkey"] == dates["_id"])
                .where(OP::IN(entries["_id"], joinIds))
                .orderBy("_id", Order::ASC)
                .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(res.count() == 4);

    for(int i=0; i < res.count(); ++i)
        Q_ASSERT(res[i].toMap()["_id"].toInt() == secondIds[i]);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);

    // --- and a lazy-lamer test: no fields means the second table's columns

    res = second_query
                .select()
                .join(objects, entries["some_fkey"] == objects["_id"])
                .join(dates, entries["date_fkey"] == dates["_id"])
                .where(OP::IN(entries["_id"], joinIds))
                .orderBy("_id", Order::ASC)
                .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(!res.isEmpty());
    Q_ASSERT(res.first().toMap().count() == 4);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);

    QVariantList firstIds;
    for(const auto& id: ids)
        firstIds << id;

    // --- the joined table's _id, filtered on it

    res = second_query
                .select(entries, {objects["_id"], entries["some_text"]})
                .join(objects, entries["some_fkey"] == objects["_id"])
                .join(dates, entries["date_fkey"] == dates["_id"])
                .where(OP::IN(objects["_id"], firstIds))
                .orderBy("_id", Order::ASC)
                .perform();
    Q_ASSERT(!second_query.hasError());
    Q_ASSERT(res.count() == 4);

    for(int i=0; i < res.count(); ++i)
        Q_ASSERT(res[i].toMap()["_id"].toInt() == ids[i]);

    if (m_showDebug)
        qInfo() << QJsonDocument::fromVariant(res);

    // -- partial cleanup ---

    QVariantList delList;
    for(const auto& id: ids3)
        delList << id;

    bool ok = third_query.delete_(OP::IN("_id", delList)).perform();
    Q_ASSERT(ok);
    Q_ASSERT(!third_query.hasError());
}

void builder_test::test_native_name_resolution()
{
    using namespace QSqlBuilder;
    const auto query = Query(TARGET_TABLE);
    Query second_query(SECOND_TABLE);
    const auto entries = TableRef(SECOND_TABLE);
    const auto objects = TableRef(TARGET_TABLE);
    const auto on = entries["some_fkey"] == objects["_id"];

    // The server resolves bare names and refuses what it cannot: a name shared
    // by both sources, in a structured or a string projection, and an unknown
    // qualified column
    second_query.select(entries, {ColumnRef("_id"), entries["some_text"]}).join(objects, on).perform();
    QVERIFY2(second_query.lastError().nativeErrorCode() == QStringLiteral("42702"),
             qPrintable(second_query.lastError().text()));
    second_query.select({"_id"}).join(objects, on).perform();
    QVERIFY2(second_query.lastError().nativeErrorCode() == QStringLiteral("42702"),
             qPrintable(second_query.lastError().text()));
    second_query.select(entries, {entries["some_text"]})
            .join(objects, objects["_id_OOOPS"] == entries["some_fkey"])
            .perform();
    QVERIFY2(second_query.lastError().nativeErrorCode() == QStringLiteral("42703"),
             qPrintable(second_query.lastError().text()));

    // a self-join: two aliases of one table, told apart by the server
    const auto parent = objects.as("p");
    const auto child = objects.as("c");
    const auto parentId = query
            .insert({"_otype", "guid", "name"})
            .values({88, QUuid::createUuid().toString(), "NATIVE_PARENT"})
            .perform();
    QVERIFY2(!query.hasError() && parentId.count() == 1, qPrintable(query.lastError().text()));
    const auto childId = query
            .insert({"_otype", "_parent", "guid", "name"})
            .values({88, parentId.first(), QUuid::createUuid().toString(), "NATIVE_CHILD"})
            .perform();
    QVERIFY2(!query.hasError() && childId.count() == 1, qPrintable(query.lastError().text()));

    const auto rows = query.select(child, {child["_id"], parent["_id"].as("parent_id"), parent["name"]})
                           .join(parent, child["_parent"] == parent["_id"])
                           .where(child["_id"] == childId.first())
                           .perform();
    QVERIFY2(!query.hasError(), qPrintable(query.lastError().text()));
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().toMap().value("_id").toInt(), childId.first());
    QCOMPARE(rows.first().toMap().value("parent_id").toInt(), parentId.first());
    QCOMPARE(rows.first().toMap().value("name").toString(), QStringLiteral("NATIVE_PARENT"));
}

void builder_test::test_injected_connection()
{
    /* A connection the test owns completely, configured like the verified
       setup one: the library must borrow it without ever opening, closing or
       removing it, and two Query objects on it share its transaction. */
    const QString INJECTED {"INJECTED_TEST"};
    const QString KEPT {"INJECTED_KEPT"};
    const QString ROLLED_BACK {"INJECTED_ROLLED_BACK"};
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), INJECTED);
        db.setHostName(m_pgHost);
        if (m_pgPort > 0)
            db.setPort(m_pgPort);
        db.setDatabaseName(m_pgDbName);
        db.setUserName(m_pgUser);
        db.setPassword(m_pgPassword);
        Q_ASSERT(db.open());

        {
            Query first(db, TARGET_TABLE);
            const Query second(db, TARGET_TABLE);
            Q_ASSERT(first.tableName() == TARGET_TABLE);
            Q_ASSERT(first.primaryKeyName() == QStringLiteral("_id"));
            Q_ASSERT(first.columnNames() == second.columnNames());

            // one connection: each Query sees what the other one autocommitted
            second.performSQL(QString("INSERT INTO %1 (_otype, guid, name) VALUES (60, 'GUID_INJECTED', '%2')")
                                  .arg(TARGET_TABLE, KEPT));
            Q_ASSERT(!second.hasError());
            const auto kept = first.select({"_id"}).where(OP::EQ("name", KEPT)).perform();
            Q_ASSERT(!first.hasError());
            Q_ASSERT(kept.count() == 1);

            // ...and a transaction started through one Query covers the other
            // one, so the rollback below discards second's insert
            bool ok = first.transact([&]{
                second.performSQL(QString("INSERT INTO %1 (_otype, guid, name) VALUES (61, 'GUID_INJECTED', '%2')")
                                      .arg(TARGET_TABLE, ROLLED_BACK));
                Q_ASSERT(!second.hasError());

                first.performSQL(QString("SELECT no_such_column FROM %1;").arg(TARGET_TABLE));
                Q_ASSERT(first.hasError());
            });
            Q_ASSERT(!ok);

            const auto check = first.select({"_id"}).where(OP::EQ("name", ROLLED_BACK)).perform();
            Q_ASSERT(!first.hasError());
            Q_ASSERT(check.isEmpty());
        }

        // both Query objects are gone: the connection is exactly as it was
        Q_ASSERT(db.isOpen());
        QSqlQuery probe(db);
        Q_ASSERT(probe.exec(QStringLiteral("SELECT current_database()")));
        Q_ASSERT(probe.next());
        Q_ASSERT(probe.value(0).toString() == m_pgDbName);
    }
    QSqlDatabase::removeDatabase(INJECTED);

    // a builder stored from a temporary Config-based Query: the temporary's
    // private connection lives until the builder is done with it
    auto retained = Query(TARGET_TABLE).select({"_id"}).where(OP::EQ("name", KEPT)).limit(1);
    const auto rows = std::move(retained).perform();
    Q_ASSERT(rows.count() == 1);
}

QTEST_MAIN(builder_test)

#include "tst_builder_test.moc"
