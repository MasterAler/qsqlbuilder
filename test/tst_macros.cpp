#include <QtTest>

// The macros before the first include of the library's headers: those of <sys/param.h> where
// it has them, otherwise two of the same shape, defined by the consumer or by a driver SDK.
#if __has_include(<sys/param.h>)
#include <sys/param.h>
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#include "Column.h"
#include "Selector.h"

/*
 * A consumer with MIN(a, b) and MAX(a, b) macros active before the first include of the
 * library's headers (the review of issue #47): the headers compile, the two factories of that
 * name are reached through their parenthesized names, and the macros keep working beside them.
 * The library defines and undefines nothing of the consumer's.
 */
class MacrosConsumerTest : public QObject
{
    Q_OBJECT

public:
    MacrosConsumerTest() = default;
    ~MacrosConsumerTest() = default;

private slots:
    void factoriesBesideTheMacros();
};

void MacrosConsumerTest::factoriesBesideTheMacros()
{
    using namespace QSqlBuilder;

    // the macros, as they were
    QCOMPARE(MIN(1, 2), 1);
    QCOMPARE(MAX(1, 2), 2);
    QCOMPARE(MIN(QStringLiteral("a"), QStringLiteral("b")), QStringLiteral("a"));
    QCOMPARE(MAX(QStringLiteral("a"), QStringLiteral("b")), QStringLiteral("b"));

    // the two factories through their parenthesized names, as a projection, a predicate and an
    // ORDER BY term; the others are reached as usual, and nothing is bound but the values
    const auto table = TableRef(QStringLiteral("t")).as(QStringLiteral("x"));
    const Column<qlonglong> id(table, QStringLiteral("id"));
    const auto built = Selector(table, {id, COUNT().as("n"), (QSqlBuilder::MIN)(id).as("low"), (QSqlBuilder::MAX)(id).as("high")})
                           .groupBy(id)
                           .having((QSqlBuilder::MIN)(id) < 3 && (QSqlBuilder::MAX)(id) >= 6)
                           .orderBy((QSqlBuilder::MAX)(id), Order::DESC)
                           .build();
    const auto* compiled = std::get_if<QSqlBuilder::CompiledQuery>(&built);
    const auto* refused = std::get_if<QSqlBuilder::CompileError>(&built);
    QVERIFY2(compiled, refused ? qPrintable(refused->message) : "the result holds neither alternative");
    QCOMPARE(compiled->sql(), QStringLiteral(
        "SELECT \"x\".\"id\", COUNT(*) AS \"n\", MIN(\"x\".\"id\") AS \"low\", MAX(\"x\".\"id\") AS \"high\" "
        "FROM \"t\" AS \"x\" GROUP BY \"x\".\"id\" "
        "HAVING (MIN(\"x\".\"id\") < ?) AND (MAX(\"x\".\"id\") >= ?) ORDER BY MAX(\"x\".\"id\") DESC;"));
    QCOMPARE(compiled->bindings(), (QVariantList{qlonglong(3), qlonglong(6)}));
}

QTEST_MAIN(MacrosConsumerTest)
#include "tst_macros.moc"
