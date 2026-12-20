#include "Query.h"

#include "Config.h"
#include "QueryContext.h"
#include "Selector.h"
#include "Inserter.h"
#include "Deleter.h"
#include "Updater.h"

#include <QSqlRecord>
#include <QSqlQuery>
#include <QSqlError>
#include <QSqlDriver>
#include <QSqlIndex>
#include <QThread>
#include <QUuid>

#include <QDebug>

#include <stdexcept>
#include <utility>

// Qt itself relies on the driver's thread (the one addDatabase() was called in)
// to reject QSqlDatabase::database() lookups from other threads.
static bool belongsToOtherThread(const QSqlDatabase& db)
{
    const QThread* owner = db.driver()->thread();
    return owner && owner != QThread::currentThread();
}

/**********************************************************************************/

bool QueryContext::LOG_QUERIES { false };

QueryContext::~QueryContext()
{
    // Only the connection this context created is touched here; a borrowed one
    // is left exactly as its owner keeps it.
    if (m_ownedConnectionName.isEmpty())
        return;

    m_DB.close();
    m_DB = QSqlDatabase();
    QSqlDatabase::removeDatabase(m_ownedConnectionName);
}

std::shared_ptr<QueryContext> QueryContext::owned(const QString& tableName, const QString& pkey)
{
    std::shared_ptr<QueryContext> context(new QueryContext);

    context->m_ownedConnectionName = QUuid::createUuid().toString();
    context->m_DB = QSqlDatabase::addDatabase(Config::DRIVER, context->m_ownedConnectionName);
    context->m_DB.setDatabaseName(Config::DBNAME);
    context->m_DB.setHostName(Config::HOSTNAME);
    context->m_DB.setUserName(Config::USERNAME);
    context->m_DB.setPassword(Config::PASSWORD);
    // Config::PORT == 0 means "driver default", for which the drivers expect -1
    context->m_DB.setPort(Config::PORT > 0 ? Config::PORT : -1);

    // On failure the shared_ptr already destroys the context, which removes
    // the registered connection before the exception leaves.
    if (!context->m_DB.open())
        throw std::runtime_error(QStringLiteral("Database was not opened: %1")
                                     .arg(context->m_DB.lastError().text()).toStdString());

    context->loadTable(tableName, pkey);
    return context;
}

std::shared_ptr<QueryContext> QueryContext::borrowed(const QSqlDatabase& db, const QString& tableName, const QString& pkey)
{
    if (!db.isValid() || !db.isOpen())
        throw std::invalid_argument("Query: a valid and open database connection is required");

    if (belongsToOtherThread(db))
        throw std::runtime_error("Query: the database connection belongs to another thread");

    std::shared_ptr<QueryContext> context(new QueryContext);
    context->m_DB = db;
    context->loadTable(tableName, pkey);
    return context;
}

QString QueryContext::connectionProblem() const
{
    if (!m_DB.isValid())
        return QStringLiteral("database connection is invalid");
    if (!m_DB.isOpen())
        return QStringLiteral("database connection is not open");
    if (belongsToOtherThread(m_DB))
        return QStringLiteral("database connection belongs to another thread");

    return QString();
}

QSqlError QueryContext::connectionError() const
{
    const QString problem = connectionProblem();
    if (problem.isNull())
        return QSqlError();

    return QSqlError(QStringLiteral("QSqlBuilder::Query"), problem, QSqlError::ConnectionError);
}

QSqlQuery QueryContext::performSQL(const QString& sql)
{
    m_lastError = connectionError();
    if (m_lastError.isValid())
        return QSqlQuery();

    QSqlQuery sqlQuery(m_DB);
    sqlQuery.exec(sql);

    if (QueryContext::LOG_QUERIES)
        qDebug() << sqlQuery.lastQuery();

    m_lastError = sqlQuery.lastError();
    return sqlQuery;
}

QStringList QueryContext::tableColumnNames(const QString& tableName) const
{
    QStringList result;

    if (!connectionProblem().isNull())
        return result;

    const QSqlRecord columns = m_DB.record(tableName);
    for(int i = 0; i < columns.count(); ++i)
        result << columns.fieldName(i);

    return result;
}

void QueryContext::loadTable(const QString& tableName, const QString& pkey)
{
    m_tableName = tableName;
    m_pkey = pkey.isEmpty() ? m_DB.primaryIndex(m_tableName).fieldName(0) : pkey;

    const QSqlRecord columns = m_DB.record(m_tableName);
    for(int i = 0; i < columns.count(); ++i)
        m_columnNames << columns.fieldName(i);
}

/**********************************************************************************/

Query::Query(const QSqlDatabase& db, const QString& tableName, const QString& pkey)
    : impl(QueryContext::borrowed(db, tableName, pkey))
{ }

Query::Query(const QString& tableName, const QString& pkey)
    : impl(QueryContext::owned(tableName, pkey))
{ }

Query::~Query() = default;

Query::Query(Query&& other) noexcept
    : impl(std::move(other.impl))
{ }

Query& Query::operator=(Query&& other) noexcept
{
    impl = std::move(other.impl);
    return *this;
}

std::shared_ptr<QueryContext> Query::contextOf(const Query* query)
{
    if (!query)
        throw std::invalid_argument("Query: a generator requires the Query it is created from");
    if (!query->impl)
        throw std::logic_error("Query: used after move");

    return query->impl;
}

void Query::setQueryLoggingEnabled(bool enabled)
{
    QueryContext::LOG_QUERIES = enabled;
}

QSqlQuery Query::performSQL(const QString& sql) const
{
    return contextOf(this)->performSQL(sql);
}

QSqlError Query::lastError() const
{
    return contextOf(this)->m_lastError;
}

bool Query::hasError() const
{
    return contextOf(this)->m_lastError.isValid();
}

QString Query::tableName() const
{
    return contextOf(this)->m_tableName;
}

QString Query::primaryKeyName() const
{
    return contextOf(this)->m_pkey;
}

QStringList Query::columnNames() const
{
    return contextOf(this)->m_columnNames;
}

QStringList Query::tableColumnNames(const QString& tableName) const
{
    return contextOf(this)->tableColumnNames(tableName);
}

Selector Query::select(const QStringList& fields) const
{
    return Selector(this, fields);
}

Inserter Query::insert(const QStringList& fields) const
{
    return Inserter(this, fields);
}

Deleter Query::delete_(OP::Clause&& whereClause) const
{
    return Deleter(this, std::forward<OP::Clause>(whereClause));
}

Updater Query::update(const QVariantMap& updateValues) const
{
    return Updater(this, updateValues);
}

bool Query::transact(std::function<void()>&& operations)
{
    QueryContext& context = *contextOf(this);

    // only the connection check is added here; error tracking inside the
    // transaction keeps its legacy behavior
    const QSqlError connectionError = context.connectionError();
    if (connectionError.isValid())
    {
        context.m_lastError = connectionError;
        return false;
    }

    bool result;

    if (context.m_DB.transaction())
    {
        std::move(operations)();

        if (hasError())
        {
            context.m_DB.rollback();
            result = false;
        }
        else
            result = context.m_DB.commit();
    }
    else
        return false;

    return result;
}
