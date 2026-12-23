#include <QtTest>

#include <QDate>
#include <QMetaType>
#include <QSqlDatabase>
#include <QSqlQuery>

#include <type_traits>

#include "QueryContext.h"
#include "SqlFragment.h"

using namespace QSqlBuilderInternal;
using namespace QSqlBuilder;

static_assert(!std::is_default_constructible_v<PreparedResult>);

class PreparedTest : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();
    void nestedFragmentsWithoutDatabase();
    void roundTripAfterCompilation();
    void operationOutcomes();
    void rawBindingsOutcomes();
};

static const QString connectionName = QStringLiteral("prepared_fixture");

void PreparedTest::cleanup()
{
    if (QSqlDatabase::contains(connectionName))
        QSqlDatabase::removeDatabase(connectionName);
}

static QVariant typedNullString()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<QString>());
#else
    return QVariant(QVariant::String);
#endif
}

void PreparedTest::nestedFragmentsWithoutDatabase()
{
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const QVariant null = typedNullString();
    const QVariant payload = QByteArray::fromHex("004100ff");
    const QVariant date = QDate(2026, 12, 20);
    const QVariant number = QVariant::fromValue(qlonglong{5000000000});
    const QVariant enabled = true;

    auto where = SqlFragment::trustedSyntax(QStringLiteral(" WHERE (stamp = "));
    where.append(SqlFragment::value(date))
         .append(SqlFragment::trustedSyntax(QStringLiteral(" OR label = ")))
         .append(SqlFragment::value(null))
         .append(SqlFragment::trustedSyntax(QStringLiteral(") AND enabled = ")))
         .append(SqlFragment::value(enabled));

    auto update = SqlFragment::trustedSyntax(QStringLiteral("UPDATE sample SET payload = "));
    update.append(SqlFragment::value(payload))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", amount = ")))
          .append(SqlFragment::value(number))
          .append(where);

    const auto compilation = update.compile();
    const auto* statement = std::get_if<CompiledQuery>(&compilation);
    QVERIFY(statement);
    QCOMPARE(statement->sql(), QStringLiteral(
        "UPDATE sample SET payload = ?, amount = ? WHERE (stamp = ? OR label = ?) AND enabled = ?"));

    const QVariantList expected{payload, number, date, null, enabled};
    QCOMPARE(statement->bindings(), expected);
    for (int i = 0; i < expected.size(); ++i)
        QCOMPARE(statement->bindings().at(i).userType(), expected.at(i).userType());
    QCOMPARE(statement->bindings().at(3).userType(), int(QMetaType::QString));
    QVERIFY(statement->bindings().at(3).isNull());
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void PreparedTest::roundTripAfterCompilation()
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        QSKIP("QSQLITE is unavailable");
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    const QString label = QStringLiteral("  O'Brien ? :name \u0416  ");
    const auto payload = QByteArray::fromHex("004100ff");
    const auto date = QDate(2026, 12, 20);
    const qlonglong number = 5000000000;

    auto insert = SqlFragment::trustedSyntax(QStringLiteral("INSERT INTO sample VALUES ("));
    insert.append(SqlFragment::value(label))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(payload))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(typedNullString()))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(date))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(true))
          .append(SqlFragment::trustedSyntax(QStringLiteral(", ")))
          .append(SqlFragment::value(QVariant::fromValue(number)))
          .append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    const auto compilation = insert.compile();
    QVERIFY(std::holds_alternative<CompiledQuery>(compilation));
    QVERIFY(QSqlDatabase::connectionNames().isEmpty());

    auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    db.setDatabaseName(QStringLiteral(":memory:"));
    QVERIFY2(db.open(), qPrintable(db.lastError().text()));
    auto context = QueryContext::borrowed(db);
    QVERIFY(context->executeSql(QStringLiteral(
        "CREATE TABLE sample (label TEXT, payload BLOB, note TEXT, stamp TEXT, enabled INTEGER, amount INTEGER)"
    )).isActive());

    const auto inserted = context->performCompiled(compilation);
    QCOMPARE(inserted.status, PreparedResult::Status::Success);
    QCOMPARE(inserted.rowsAffected, 1);
    QVERIFY(!inserted.error.isValid());

    auto select = SqlFragment::trustedSyntax(QStringLiteral(
        "SELECT label, payload, note, stamp, enabled, amount FROM sample WHERE label = "));
    select.append(SqlFragment::value(label));
    const auto result = context->performCompiled(select.compile());
    context.reset();
    QVERIFY(db.isOpen());
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(connectionName);

    QCOMPARE(result.status, PreparedResult::Status::Success);
    QVERIFY(!result.error.isValid());
    const QStringList columns{QStringLiteral("label"), QStringLiteral("payload"), QStringLiteral("note"),
                              QStringLiteral("stamp"), QStringLiteral("enabled"), QStringLiteral("amount")};
    QCOMPARE(result.columns, columns);
    QCOMPARE(result.rows.size(), 1);
    const auto& row = result.rows.constFirst();
    QCOMPARE(row.size(), columns.size());
    QCOMPARE(row.at(0).toString(), label);
    QCOMPARE(row.at(1).toByteArray(), payload);
    QVERIFY(row.at(2).isNull());
    QCOMPARE(row.at(3).toDate(), date);
    QCOMPARE(row.at(4).toBool(), true);
    QCOMPARE(row.at(5).toLongLong(), number);
}

void PreparedTest::operationOutcomes()
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        QSKIP("QSQLITE is unavailable");

    auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    db.setDatabaseName(QStringLiteral(":memory:"));
    QVERIFY2(db.open(), qPrintable(db.lastError().text()));
    auto context = QueryContext::borrowed(db);
    QVERIFY(context->executeSql(QStringLiteral("CREATE TABLE sample (id INTEGER PRIMARY KEY)")).isActive());

    const auto badSql = QStringLiteral("SELECT FROM sample");
    const auto referenceError = [&] {
        QSqlQuery query(context->m_DB);
        query.prepare(badSql);
        return query.lastError();
    }();
    const auto prepareFailure = context->performCompiled(SqlFragment::trustedSyntax(badSql).compile());
    QCOMPARE(prepareFailure.status, PreparedResult::Status::PrepareError);
    QVERIFY(referenceError.isValid());
    QCOMPARE(prepareFailure.error.nativeErrorCode(), referenceError.nativeErrorCode());
    QCOMPARE(prepareFailure.error.driverText(), referenceError.driverText());
    QCOMPARE(prepareFailure.error.databaseText(), referenceError.databaseText());

    auto insert = SqlFragment::trustedSyntax(QStringLiteral("INSERT INTO sample VALUES ("));
    insert.append(SqlFragment::value(1)).append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    const auto compiledInsert = insert.compile();
    QCOMPARE(context->performCompiled(compiledInsert).status, PreparedResult::Status::Success);
    const auto execFailure = context->performCompiled(compiledInsert);
    QCOMPARE(execFailure.status, PreparedResult::Status::ExecError);
    QVERIFY(execFailure.error.isValid());
    QCOMPARE(context->m_lastError.text(), execFailure.error.text());

    const auto selectNone = SqlFragment::trustedSyntax(QStringLiteral("SELECT id FROM sample WHERE id = 2"))
                                .compile();
    const auto zeroRows = context->performCompiled(selectNone);
    QCOMPARE(zeroRows.status, PreparedResult::Status::Success);
    QCOMPARE(zeroRows.columns, QStringList{QStringLiteral("id")});
    QVERIFY(zeroRows.rows.isEmpty());
    QVERIFY(!zeroRows.error.isValid());
    QVERIFY(!context->m_lastError.isValid());

    db.close();
    const auto connectionFailure = context->performCompiled(selectNone);
    QCOMPARE(connectionFailure.status, PreparedResult::Status::ConnectionError);
    QCOMPARE(connectionFailure.error.type(), QSqlError::ConnectionError);

    const auto invalid = SqlFragment::trustedSyntax(QStringLiteral(" \n ")).compile();
    QVERIFY(std::holds_alternative<CompileError>(invalid));
    const auto compileFailure = context->performCompiled(invalid);
    QCOMPARE(compileFailure.status, PreparedResult::Status::CompileError);
    QCOMPARE(compileFailure.error.databaseText(), std::get<CompileError>(invalid).message);

    // A statement read off the connection before it can be compiled, as a SELECT with an
    // implicit projection is, has no compilation to blame without a usable connection
    const auto fromClosedConnection = context->performCompiled(invalid, QueryContext::ResultColumns::Ordered, true);
    QCOMPARE(fromClosedConnection.status, PreparedResult::Status::ConnectionError);
    QCOMPARE(fromClosedConnection.error.type(), QSqlError::ConnectionError);

    context.reset();
    QVERIFY(prepareFailure.error.isValid());
    QVERIFY(execFailure.error.isValid());
    QVERIFY(connectionFailure.error.isValid());
    QVERIFY(compileFailure.error.isValid());
}

// Raw SQL with bound values (issue #37) through the context: the driver's own
// error at prepare() and at exec(), a success clearing it, and a closed
// connection refused before the driver
void PreparedTest::rawBindingsOutcomes()
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        QSKIP("QSQLITE is unavailable");

    auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    db.setDatabaseName(QStringLiteral(":memory:"));
    QVERIFY2(db.open(), qPrintable(db.lastError().text()));
    auto context = QueryContext::borrowed(db);
    QVERIFY(context->executeSql(QStringLiteral(
        "CREATE TABLE sample (id INTEGER PRIMARY KEY, k TEXT NOT NULL)")).isActive());

    // What the driver tells a caller that prepares and executes the same statement itself
    const auto directError = [&context](const QString& sql, const QVariantList& bindings) {
        QSqlQuery query(context->m_DB);
        if (!query.prepare(sql))
            return query.lastError();
        for (const QVariant& value : bindings)
            query.addBindValue(value);
        query.exec();
        return query.lastError();
    };

    const auto badSql = QStringLiteral("INSERT INTO sample (no_such_column) VALUES (?)");
    const auto prepareReference = directError(badSql, {QStringLiteral("x")});
    const auto prepareFailure = context->executeSql(badSql, {QStringLiteral("x")});
    QVERIFY(prepareReference.isValid());
    QVERIFY(!prepareFailure.isActive());
    QCOMPARE(prepareFailure.lastError().text(), context->m_lastError.text());
    QCOMPARE(context->m_lastError.type(), prepareReference.type());
    QCOMPARE(context->m_lastError.nativeErrorCode(), prepareReference.nativeErrorCode());
    QCOMPARE(context->m_lastError.driverText(), prepareReference.driverText());
    QCOMPARE(context->m_lastError.databaseText(), prepareReference.databaseText());

    const auto insert = QStringLiteral("INSERT INTO sample (id, k) VALUES (?, ?)");
    const QVariantList row{1, QStringLiteral("first")};
    QVERIFY(context->executeSql(insert, row).isActive());
    QVERIFY(!context->m_lastError.isValid());

    // the same key again: prepared well, refused in execution
    const auto execReference = directError(insert, row);
    const auto execFailure = context->executeSql(insert, row);
    QVERIFY(execReference.isValid());
    QVERIFY(!execFailure.isActive());
    QCOMPARE(context->m_lastError.type(), execReference.type());
    QCOMPARE(context->m_lastError.nativeErrorCode(), execReference.nativeErrorCode());
    QCOMPARE(context->m_lastError.driverText(), execReference.driverText());
    QCOMPARE(context->m_lastError.databaseText(), execReference.databaseText());

    // one value lands in its placeholder, and the error is gone with the next success
    QSqlQuery selected = context->executeSql(QStringLiteral("SELECT k FROM sample WHERE id = ?"), {1});
    QVERIFY(selected.isActive());
    QVERIFY(!context->m_lastError.isValid());
    QVERIFY(selected.next());
    QCOMPARE(selected.value(0).toString(), QStringLiteral("first"));
    QVERIFY(!selected.next());

    db.close();
    const auto refused = context->executeSql(QStringLiteral("SELECT 1"), {1});
    QVERIFY(!refused.isActive());
    QVERIFY(refused.driver() != context->m_DB.driver());
    QCOMPARE(context->m_lastError.type(), QSqlError::ConnectionError);

    context.reset();
}

QTEST_GUILESS_MAIN(PreparedTest)
#include "tst_prepared.moc"
