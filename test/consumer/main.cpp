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

#include <QLoggingCategory>
#include <QUuid>
#include <stdexcept>


using namespace QSqlBuilder;

struct Users {
    explicit Users(QString alias = {})
        : table(aliased("users", alias)) {}

    TableRef table;
    Column<qlonglong> id     {table, "id"};
    Column<QString>   name   {table, "name"};
    Column<QString>   email  {table, "email"};
    Column<qlonglong> roleId {table, "role_id"};
    Column<bool>      active {table, "active"};

    operator TableRef() const { return table; }
};

struct Roles {
    explicit Roles(QString alias = {})
        : table(aliased("roles", alias)) {}

    TableRef table;
    Column<qlonglong> id    {table, "id"};
    Column<QString>   title {table, "title"};

    operator TableRef() const { return table; }
};


void example0(QSqlDatabase db) {
Query query(db);
const TableRef users("users");
const auto u = users.as("u");
const auto m = users.as("m");
const auto selected = query.select(u, {u["name"], m["name"].as("mentor")})
    .join(m, u["mentor_id"] == m["id"])
    .where(OP::EQ(u["id"], 2))
    .execute();
if (!selected)
    qWarning() << selected.error.text();
else
    for (const auto& row : selected.rows)
        qDebug() << row.value("name") << row.value("mentor");
if (!selected || selected.rows.size()!=1) qFatal("join");

}
void example1() {
{
    QSqlDatabase db = QSqlDatabase::addDatabase("QPSQL", "my_connection");
    db.setHostName("127.0.0.1");
    db.setDatabaseName("db_name");
    db.setUserName("root");
    if (!db.open()) {
        qWarning() << db.lastError().text();
    } else {
        Query query(db);                             // db is borrowed, not taken over
        auto selected = query.select("my_table", {"id", "name"}).execute();
        if (selected)
            for (const auto& row : selected.rows)
                qDebug() << row.value("name");
        else
            qWarning() << selected.error.text();

        Query another(db); // same connection, same transaction
        QSqlQuery raw = another.executeSql("SELECT 1");
    }
} // db, the builders and any open cursors are gone before removeDatabase()
QSqlDatabase::removeDatabase("my_connection");   // the owner disposes of the connection itself

}
void example2(QSqlDatabase db) {
auto pending = Query(db).select("my_table", {"id"}).where(OP::GT("id", 10));
auto result = std::move(pending).execute(); // fine, the temporary Query is long gone
if (!result)
    qWarning() << result.error.text();

}
void example3(QSqlDatabase db) {


QLoggingCategory::setFilterRules("qsqlbuilder.sql.debug=true");

}
void example4(QSqlDatabase db) {
using namespace QSqlBuilder;

Query query(db);
auto users = query.select("users", {"id", "name"})
    .where(OP::EQ("active", true))
    .orderBy("name", Order::ASC)
    .execute();
auto created = query.insert("users", {"name", "age"}).values({"Alice", 25}).returning({"id"}).execute();
auto changed = query.update("users").set("name", "Alice")
    .where(OP::EQ("id", 42)).execute();
auto removed = query.deleteFrom("users").where(OP::EQ("id", 42)).execute();

}
void example5(QSqlDatabase db) {
Query query(db);
const auto u = TableRef::qualified({"sales", "users"}).as("u");
const auto r = TableRef::qualified({"sales", "roles"}).as("r");
auto users = query.selectAll(u).join(r, u["role_id"] == r["id"]).execute();

}
void example6(QSqlDatabase db) {


using namespace QSqlBuilder;

auto built = Selector("my_table", {"id", "name"})
    .where(OP::EQ("name", QStringLiteral("r.id")))
    .build();
// SELECT "my_table"."id", "my_table"."name" FROM "my_table" WHERE "name" = ?;
// bindings: one QString containing r.id

}
void example7(QSqlDatabase db) {
using namespace QSqlBuilder;

const auto u = TableRef::qualified({"main", "users"}).as("u");
const auto r = TableRef("roles").as("r");
const auto sameRole = u["role_id"] == r["id"];        // two identifiers
const auto hasName = u["name"] == QStringLiteral("r.id");  // one bound value

auto built = Selector(u, {u["id"].as("user_id"), u["name"]}).where(hasName).build();
auto result = Query(db).select(u, {u["id"].as("user_id"), u["name"]}).where(hasName).execute();
if (!result)
    qWarning() << result.error.text();

}
void example8(QSqlDatabase db) {
const Users u("u");
const Roles r("r");
auto rows = Query(db).select(u, {u.id, u.name.as("user_name"), r.title})
    .join(r, u.roleId == r.id)
    .where(u.active == true && u.id > 100)
    .execute().rows;

}
void example9(QSqlDatabase db) {
const Users u("u");
auto rows = Query(db).select(u, {u.id, u.name})
    .where(u.name.like("Al%")         // "u"."name" LIKE ?, the pattern bound as given
        && u.id.between(100, 200)     // "u"."id" BETWEEN ? AND ?, both bounds inclusive
        && u.roleId.notIn({1, 2})     // NOT ("u"."role_id" IN (?, ?))
        && u.email.isNotNull())       // NOT ("u"."email" IS NULL)
    .execute().rows;

}
void example10(QSqlDatabase db) {
using namespace QSqlBuilder;

const Users u;
Query query(db);

auto updated = query.update(u)
    .set(u.name, "Alice")
    .set(u.active, true)
    .set(u.roleId, sqlNull)       // a NULL of the column's own type
    .where(u.id == 42)
    .execute();
// UPDATE "users" SET "name" = ?, "active" = ?, "role_id" = ? WHERE "users"."id" = ?;

auto removed = query.deleteFrom(u)
    .where(u.id == 42)
    .execute();
// DELETE FROM "users" WHERE "users"."id" = ?;

}
void example11(QSqlDatabase db) {
using namespace QSqlBuilder;

Query query(db);
auto result = query.insert("users", {"name", "role_id"})
    .values({"Alice", 42}).values({"Bob", 17}).returning({"id"}).execute();

const TableRef table("users");
auto other = query.insert(table, {table["name"], table["role_id"]})
    .values({"Eve", 19}).returning({table["id"]}).execute();

}
void example12(QSqlDatabase db) {
using namespace QSqlBuilder;

const Users u;
Query query(db);

auto result = query.insert(u, u.name, u.active, u.roleId)
    .values("Alice", true, 42)
    .values("Bob", false, sqlNull)
    .returning({u.id, u.name})
    .execute();
// INSERT INTO "users" ("name", "active", "role_id") VALUES (?, ?, ?), (?, ?, ?) RETURNING "id", "name";

}
void example13(QSqlDatabase db) {
const auto query = Query(db);
QSqlQuery q = query.executeSql("SELECT id, name FROM my_table ORDER BY id");

}
void example14(QSqlDatabase db) {
const int cameraId=4, since=10;
const auto query = Query(db);
QSqlQuery recent = query.executeSql(
    "WITH recent AS (SELECT * FROM events WHERE created_at > ?) "
    "SELECT * FROM recent WHERE camera_id = ?",
    {since, cameraId});
if (query.hasError())
    qWarning() << query.lastError().text();
else
    while (recent.next())
        qDebug() << recent.value("camera_id");

}
void example15(QSqlDatabase db) {
auto res = Query(db)
                .select("my_table", {"id", "name"})
                .where(OP::EQ("some_field", "some_value") && OP::LE("id", 1234))
                .orderBy("id", Order::DESC)
                .limit(3)
                .offset(20)
                .execute();
if (!res)
    qWarning() << res.error.text();

auto matches = Query(db)
        .select("my_table", {"id", "name", "guid"})
        .where(OP::IN("id", {23, 55, 66, 77}) || OP::IS_NOT_NULL("some_key"))
        .orderBy("id", Order::ASC)
        .execute();
if (matches)                                     // succeeded(): a failed SELECT has an error instead
    for (const auto& row : matches.rows)
        qDebug() << row.value("name");
else
    qWarning() << matches.error.text();

}
void example16(QSqlDatabase db) {
const auto query = Query(db); // yeah, you can have a variable
const auto result = query.deleteFrom("my_table").where(OP::EQ("id", 11)).execute();
if (!result)
    qWarning() << result.error.text();
else if (result.rowsAffected == 0)
    qInfo() << "no such row";            // executed fine, nothing matched
else if (result.rowsAffected < 0)
    qInfo() << "deleted, count unknown"; // executed fine, the driver reports no count
else
    qInfo() << result.rowsAffected << "row(s) deleted";

}
void example17(QSqlDatabase db) {
Query query(db);
const auto updated = query
    .update("my_table").set("descr", "OLOLOLO")
    .where(OP::LE("id", 100500))
    .execute();
if (!updated)
    qWarning() << updated.error.text();
else
    qInfo() << "Rows affected:" << updated.rowsAffected;

}
void example18(QSqlDatabase db) {
Query users(db);
auto plain = users.insert("users", {"name"}).values({"Alice"}).execute();
auto returned = users.insert("users", {"name"}).values({"Bob"}).values({"Eve"})
                    .returning({"id", "name", "created_at"}).execute();
if (returned.succeeded())
    for (const auto& row : returned.rows)
        qInfo() << row.value("id");
else
    qWarning() << returned.error.text();

}
void example19(QSqlDatabase db) {



Query query(db);
const QString TARGET_TABLE = QStringLiteral("transaction_demo");
if (!query.executeSql("CREATE TEMP TABLE transaction_demo ("
                      "_id INTEGER PRIMARY KEY, _otype INTEGER, guid TEXT UNIQUE, name TEXT)").isActive())
    throw std::runtime_error(query.lastError().text().toStdString());

const auto GOOD_NAME = QUuid::createUuid().toString();
const auto committed = query.transact([&query, &TARGET_TABLE, &GOOD_NAME] {
    const auto inserted = query
            .insert(TARGET_TABLE, {"_otype", "guid", "name"})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .values({33, QUuid::createUuid().toString(), GOOD_NAME})
            .returning({"_id"})
            .execute();

    if (!inserted)
        return; // transact() has already recorded the failure
    if (inserted.rows.size() != 2)
        throw std::runtime_error("Expected two inserted rows");

    const auto id = inserted.rows.first().value("_id");
    query.deleteFrom(TARGET_TABLE).where(OP::EQ("_id", id)).execute();
});
if (!committed)
    throw std::runtime_error(committed.error.text().toStdString());

// The transaction has committed. Let's check there's only one of our two records left.
const auto check1 = query.selectAll(TARGET_TABLE).where(OP::EQ("name", GOOD_NAME)).execute();
Q_ASSERT(check1);
Q_ASSERT(check1.rows.count() == 1);
if (!check1 || check1.rows.size()!=1) qFatal("commit");
{
const auto marker = QUuid::createUuid().toString();
const auto result = query.transact([&query, &TARGET_TABLE, &marker] {
    const auto inserted = query.insert(TARGET_TABLE, {"_otype", "guid", "name"})
        .values({33, QUuid::createUuid().toString(), marker})
        .values({33, QUuid::createUuid().toString(), marker})
        .returning({"_id"})
        .execute();

    if (!inserted)
        return;
    if (inserted.rows.size() != 2)
        throw std::runtime_error("Expected two inserted rows");

    const auto first = inserted.rows.first().value("_id");
    const auto last = inserted.rows.last().value("_id");

    // Oops! The first row already has this ID.
    query.update(TARGET_TABLE).set("_id", first).where(OP::EQ("_id", last)).execute();
});

if (!result)
    qWarning() << result.error.text();

Q_ASSERT(result.status == QSqlBuilder::TransactionStatus::RolledBack);

// Did either row survive?
const auto remaining = query.select(TARGET_TABLE, {"_id"}).where(OP::EQ("name", marker)).execute();
Q_ASSERT(remaining);
Q_ASSERT(remaining.rows.isEmpty());

if(result.status!=TransactionStatus::RolledBack || !remaining || !remaining.rows.isEmpty()) qFatal("rollback");
}
{
const auto marker = QUuid::createUuid().toString();
const auto result = query.transact([&query, &TARGET_TABLE, &marker] {
    const auto inserted = query.insert(TARGET_TABLE, {"_otype", "guid", "name"})
        .values({33, QUuid::createUuid().toString(), marker})
        .values({33, QUuid::createUuid().toString(), marker})
        .returning({"_id"})
        .execute();

    if (!inserted)
        return;
    if (inserted.rows.size() != 2)
        throw std::runtime_error("Expected two inserted rows");

    const auto first = inserted.rows.first().value("_id");
    const auto last = inserted.rows.last().value("_id");

    // Oops! The first row already has this ID.
query.update(TARGET_TABLE).where(OP::EQ("_id", last)).execute();

});

if (!result)
    qWarning() << result.error.text();

Q_ASSERT(result.status == QSqlBuilder::TransactionStatus::RolledBack);

// Did either row survive?
const auto remaining = query.select(TARGET_TABLE, {"_id"}).where(OP::EQ("name", marker)).execute();
Q_ASSERT(remaining);
Q_ASSERT(remaining.rows.isEmpty());

if(result.status!=TransactionStatus::RolledBack || !remaining || !remaining.rows.isEmpty()) qFatal("rollback");
}

}
void example20(QSqlDatabase db) {

}
void example21(QSqlDatabase db) {

}
void example22(QSqlDatabase db) {
using namespace QSqlBuilder;

const auto u = TableRef("users").as("u");
const auto r = TableRef("roles").as("r");
const auto t = TableRef("teams").as("t");

auto rows = Query(db).select(u, {u["id"].as("user_id"), r["id"].as("role_id"), t["name"]})
    .join(r, u["role_id"] == r["id"])
    .join(t, (r["team_id"] == t["id"]) && (t["active"] == true), Join::LEFT)
    .where(u["active"] == true)
    .execute().rows;
// Using u and r from the first JOIN example
auto s = Query(db).select(u, {u["id"], u["name"]});
s = std::move(s).join(r, u["role_id"] == r["id"]);
auto result = std::move(s).execute();

}
void example23(QSqlDatabase db) {

}
void example24(QSqlDatabase db) {
using namespace QSqlBuilder;

// Once upon a time: .join("other_table_name", {"some_fkey", "id"}, Join::INNER, true)
// and whose "id" was that, the base one or the joined one?
const auto query = Query(db);
const auto base = TableRef(QStringLiteral("my_table"));
const auto other = TableRef("other_table_name");

auto rows = query.select(base, {other["id"], base["some_text"], other["name"]})
    .join(other, base["some_fkey"] == other["id"])
    .orderBy("some_text", Order::ASC)
    .execute().rows;

}
void example25(QSqlDatabase db) {
const Users u("u");
auto grouped = Query(db).select(u, {u.roleId, u.active, COUNT().as("total")})
    .groupBy(u.roleId).groupBy(u.active)
    .orderBy(u.roleId, Order::ASC).orderBy(u.active, Order::DESC)
    .execute().rows;
// SELECT "u"."role_id", "u"."active", COUNT(*) AS "total" FROM "users" AS "u"
// GROUP BY "u"."role_id", "u"."active" ORDER BY "u"."role_id" ASC, "u"."active" DESC;

auto roles = Query(db).select(u, {u.roleId}).distinct().orderBy(u.roleId, Order::ASC).execute().rows;
// SELECT DISTINCT "u"."role_id" FROM "users" AS "u" ORDER BY "u"."role_id" ASC;

}
void example26(QSqlDatabase db) {
const TableRef users("users");
const RawSql folded("LOWER(name)");
auto duplicates = Query(db).select(users, {folded.as("name_key"), COUNT().as("total")})
    .groupBy(folded)
    .having(COUNT() > 1)
    .orderBy(folded, Order::ASC)
    .execute();
if (!duplicates || duplicates.rows.size()!=1) qFatal("grouping");

}
void example27(QSqlDatabase db) {
const Users u("u");
auto roles = Query(db).select(u, {u.roleId, COUNT().as("users"), AVG(u.id).as("mean_id")})
    .where(u.active == true)
    .groupBy(u.roleId)
    .having(COUNT() >= 2 && AVG(u.id) > 100)
    .orderBy(AVG(u.id), Order::DESC)
    .execute().rows;
// SELECT "u"."role_id", COUNT(*) AS "users", AVG("u"."id") AS "mean_id" FROM "users" AS "u"
// WHERE "u"."active" = ? GROUP BY "u"."role_id" HAVING (COUNT(*) >= ?) AND (AVG("u"."id") > ?)
// ORDER BY AVG("u"."id") DESC;

}
void example28() {
QSqlDatabase db = QSqlDatabase::addDatabase("QODBC", "mssql");
db.setDatabaseName("DRIVER={ODBC Driver 18 for SQL Server};SERVER=host,1433;"
                   "DATABASE=db_name;UID=user;PWD=password;TrustServerCertificate=yes;");
if (!db.open())
{
    qWarning() << db.lastError().text();
    return;   // a Query over a closed connection is refused at construction
}
Query users(db);
auto row = users.insert("users", {"name"}).values({"Alice"}).returning({"id"}).execute();
// INSERT INTO [users] ([name]) OUTPUT INSERTED.[id] VALUES (?);
auto page = users.select("users", {"id", "name"}).orderBy("id", Order::ASC).offset(20).limit(10).execute().rows;
// SELECT [users].[id], [users].[name] FROM [users] ORDER BY [users].[id] ASC OFFSET ? ROWS FETCH NEXT ? ROWS ONLY;

}
void example29(QSqlDatabase db) {
using namespace QSqlBuilder;
const auto query = Query(db);

const TableRef table(QStringLiteral("my_table"));

auto res = query.selectAll(table)   // SELECT "my_table".* FROM "my_table"
            .orderBy("_id", Order::ASC)
            .limit(5)
            .execute().rows;

auto stats = query.select(table, {COUNT().as("count"), MAX(table["_id"]).as("max_id")})
    .execute();
if (stats && !stats.rows.isEmpty())
    qDebug() << stats.rows.first().value("count") << stats.rows.first().value("max_id");

}
void verifyReadme(QSqlDatabase db) {
QSqlQuery q(db);
for(auto sql : {"CREATE TABLE roles(id INTEGER PRIMARY KEY, title TEXT, team_id INTEGER)", "CREATE TABLE teams(id INTEGER PRIMARY KEY,name TEXT,active INT)", "CREATE TABLE my_table(_id INTEGER,id INTEGER,name TEXT, guid TEXT,some_field TEXT,some_key INT,some_fkey INT,some_text TEXT,descr TEXT)", "CREATE TABLE other_table_name(id INT,name TEXT)", "CREATE TABLE events(camera_id INT,created_at INT)", "ATTACH DATABASE ':memory:' AS sales", "CREATE TABLE sales.users(id INTEGER,role_id INTEGER)", "CREATE TABLE sales.roles(id INTEGER)", "ALTER TABLE users ADD COLUMN role_id INT", "ALTER TABLE users ADD COLUMN created_at TEXT","ALTER TABLE users ADD COLUMN active INT","ALTER TABLE users ADD COLUMN age INT","ALTER TABLE users ADD COLUMN email TEXT","INSERT INTO users(name) VALUES ('ADA')"}) if(!q.exec(sql)) qFatal("%s",qPrintable(q.lastError().text()));
example26(db);
if(!q.exec("select sqlite_version()") || !q.next()) qFatal("version");
const bool returning=q.value(0).toString().section('.',1,1).toInt()>=35;
q.finish();
if(returning) example19(db);


example2(db);

if(returning) example4(db);
example5(db);
example6(db);
example7(db);
example8(db);
example9(db);
example10(db);
if(returning) example11(db);
if(returning) example12(db);
example13(db);
example14(db);
example15(db);
example16(db);
example17(db);
if(returning) example18(db);



example22(db);

example24(db);
example25(db);

example27(db);

example29(db);
}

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

        example0(db);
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
        verifyReadme(db);
        return true;
    }();
    QSqlDatabase::removeDatabase(connectionName);
    return passed ? 0 : 1;
}
