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
        if (!query.executeSql("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, mentor_id INTEGER)").isActive())
        {
            qCritical() << query.lastError().text();
            return false;
        }

        const TableRef users("users");
        const Column<int> id(users, "id");
        const Column<QString> name(users, "name");
        const auto transaction = query.transact([&] {
            query.insert(users, id, name).values(1, "Ada").values(2, "Bob").execute();
            query.update("users").set("mentor_id", 1).where(OP::EQ("id", 2)).execute();
        });
        if (!transaction.committed())
        {
            qCritical() << transaction.error.text();
            return false;
        }

        const auto u = users.as("u");
        const auto m = users.as("m");
        const auto selected = query.select(u, {u["name"], m["name"].as("mentor")})
            .join(m, u["mentor_id"] == m["id"])
            .where(OP::EQ(u["id"], 2))
            .execute();
        if (!selected || selected.rows.size() != 1
            || selected.rows.first().value("name").toString() != "Bob"
            || selected.rows.first().value("mentor").toString() != "Ada")
        {
            qCritical() << "Unexpected SELECT result" << selected.error.text() << selected.rows;
            return false;
        }

        const auto removed = query.deleteFrom("users").where(OP::EQ("id", 2)).execute();
        if (!removed)
        {
            qCritical() << removed.error.text();
            return false;
        }

        auto remaining = query.executeSql("SELECT name FROM users WHERE id >= ? ORDER BY id", {1});
        if (!remaining.next() || remaining.value(0).toString() != "Ada"
            || remaining.next() || remaining.lastError().isValid())
        {
            qCritical() << "Expected only Ada" << query.lastError().text() << remaining.lastError().text();
            return false;
        }
        return true;
    }();
    QSqlDatabase::removeDatabase(connectionName);
    return passed ? 0 : 1;
}
