#include <QSqlBuilder/QSqlBuilder.h>

#include <QCoreApplication>
#include <QDebug>
#include <QSqlDatabase>
#include <QSqlError>

#if __has_include(<QueryContext.h>) || __has_include(<SqlFragment.h>) || __has_include(<DialectTraits.h>) \
    || __has_include(<QSqlBuilder/QueryContext.h>) || __has_include(<QSqlBuilder/SqlFragment.h>) \
    || __has_include(<QSqlBuilder/DialectTraits.h>)
#error QSqlBuilder implementation headers are visible to the consumer
#endif

int main(int argc, char* argv[])
{
    using namespace QSqlBuilder;

    QCoreApplication app(argc, argv);
    const auto connectionName = QStringLiteral("qsqlbuilder_consumer");
    const bool passed = [&] {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        db.setDatabaseName(QStringLiteral(":memory:"));
        if (!db.open())
        {
            qCritical() << db.lastError().text();
            return false;
        }

        Query query(db);
        if (!query.executeSql("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL)").isActive())
        {
            qCritical() << query.lastError().text();
            return false;
        }

        const TableRef users("users");
        const Column<int> id(users, "id");
        const Column<QString> name(users, "name");
        const auto transaction = query.transact([&] {
            query.insert(users, id, name).values(1, "Ada").execute();
        });
        if (!transaction.committed())
        {
            qCritical() << transaction.error.text();
            return false;
        }

        const SelectResult selected = query.select(users, {name}).where(OP::EQ(id, 1)).execute();
        if (selected && selected.rows.size() == 1 && selected.rows.first().value("name").toString() == "Ada")
            return true;

        qCritical() << "Unexpected SELECT result" << selected.error.text() << selected.rows;
        return false;
    }();
    QSqlDatabase::removeDatabase(connectionName);
    return passed ? 0 : 1;
}
