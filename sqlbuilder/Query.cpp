#include "Query.h"

#include "Config.h"
#include "QueryContext.h"
#include "Selector.h"
#include "Inserter.h"
#include "Deleter.h"
#include "Updater.h"

#include <QHash>
#include <QSet>
#include <QSqlRecord>
#include <QSqlQuery>
#include <QSqlError>
#include <QSqlDriver>
#include <QSqlIndex>
#include <QThread>
#include <QUuid>

#include <QDebug>

#include <exception>
#include <stdexcept>
#include <utility>

// Why the driver must not be used from the calling thread, or a null QString.
// Driver methods are virtual, so the thread is verified before anything is
// asked of the driver; Qt itself refuses QSqlDatabase::database() from other
// threads on the same basis. currentThread() comes first: a thread without a
// QThread object yet is adopted there, so its own driver's thread reads back.
static QString threadProblem(const QSqlDatabase& db)
{
    const QThread* const self = QThread::currentThread();
    const QThread* const owner = db.driver()->thread();

    if (!owner)
        return QStringLiteral("database connection has no owning thread");
    if (owner != self)
        return QStringLiteral("database connection belongs to another thread");

    return QString();
}

// QSqlQuery() itself goes through Qt's qInit() and, when the application has a
// default connection, attaches the query to that unrelated database.
static QSqlQuery detachedQuery()
{
    return QSqlQuery(static_cast<QSqlResult*>(nullptr));
}

namespace {

// The transactions this thread runs, by connection name: Query objects on one
// connection have separate contexts but a single database transaction, and a
// connection is used from one thread only, as Qt requires, so nothing is
// shared between connections or threads and nothing needs locking.
thread_local QHash<QString, TransactionScope*> transactions;

// The driver's reason for a failed BEGIN, COMMIT, ROLLBACK, prepare() or exec().
// QSqlDatabase and QSqlQuery also return false without recording one, so the
// library then supplies the fact itself.
QSqlError callFailure(const QSqlError& error, QSqlError::ErrorType type, const QString& fallback)
{
    return error.isValid() ? error : QSqlError(QStringLiteral("QSqlBuilder::Query"), fallback, type);
}

}

/**********************************************************************************/

std::atomic<bool> QueryContext::LOG_QUERIES { false };

TransactionScope::TransactionScope(const QSqlDatabase& db)
    : m_connectionName(db.connectionName())
{
    transactions.insert(m_connectionName, this);
}

TransactionScope::~TransactionScope()
{
    transactions.remove(m_connectionName);
}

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

std::shared_ptr<QueryContext> QueryContext::owned()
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

    context->resolveDialect(std::nullopt);
    return context;
}

std::shared_ptr<QueryContext> QueryContext::borrowed(const QSqlDatabase& db,
                                                     std::optional<QSqlBuilder::Dialect> dialect)
{
    if (!db.isValid())
        throw std::invalid_argument("Query: a valid database connection is required");

    const QString affinity = threadProblem(db);
    if (!affinity.isNull())
        throw std::runtime_error(QStringLiteral("Query: the %1").arg(affinity).toStdString());

    if (!db.isOpen())
        throw std::invalid_argument("Query: an open database connection is required");

    std::shared_ptr<QueryContext> context(new QueryContext);
    context->m_DB = db;
    context->resolveDialect(dialect);
    return context;
}

void QueryContext::resolveDialect(std::optional<QSqlBuilder::Dialect> dialect)
{
    using QSqlBuilder::Dialect;
    std::optional<Dialect> detected;
    const auto dbms = m_DB.driver()->dbmsType();
    switch (dbms)
    {
    case QSqlDriver::PostgreSQL: detected = Dialect::PostgreSQL; break;
    case QSqlDriver::SQLite: detected = Dialect::SQLite; break;
    case QSqlDriver::MSSqlServer: detected = Dialect::SqlServer; break;
    case QSqlDriver::UnknownDbms: break;
    default:
        throw std::invalid_argument("QSqlBuilder: the driver reports an unsupported DBMS");
    }

    if (!dialect && !detected)
        throw std::invalid_argument("QSqlBuilder: unknown DBMS; pass an explicit Dialect to Query(db, dialect)");

    m_dialect = dialect ? *dialect : *detected;
    m_canProbeSQLite = !detected || detected == Dialect::SQLite;
    QSqlBuilderInternal::DialectTraits::standalone(m_dialect);
}

QSqlBuilderInternal::DialectTraits QueryContext::dialectTraits() const
{
    return QSqlBuilderInternal::DialectTraits::standalone(m_dialect);
}

QSqlBuilderInternal::DialectTraits QueryContext::versionedDialectTraits() const
{
    using namespace QSqlBuilderInternal;
    auto traits = dialectTraits();
    if (m_dialect == QSqlBuilder::Dialect::SQLite && !connectionError().isValid())
    {
        QVersionNumber version;
        if (m_canProbeSQLite)
        {
            if (m_sqliteVersion.isNull() && !transactionFailure().isValid())
            {
                QSqlQuery query(m_DB);
                if (query.exec(QStringLiteral("SELECT sqlite_version()")) && query.next())
                    m_sqliteVersion = QVersionNumber::fromString(query.value(0).toString());
            }
            version = m_sqliteVersion;
        }
        if (version < QVersionNumber(3, 35))
            traits.insertResult = InsertResultSyntax::Unsupported;
        traits.rightJoin = version >= QVersionNumber(3, 39);
    }
    return traits;
}

QueryContext& QueryContext::forExecution(QueryContext* context)
{
    if (!context)
        throw std::logic_error("A builder constructed without a Query can only be compiled");
    return *context;
}

bool QueryContext::transactionActive() const
{
    return transactions.contains(m_DB.connectionName());
}

QSqlError QueryContext::transactionFailure() const
{
    const TransactionScope* const transaction = transactions.value(m_DB.connectionName());
    if (!transaction || !transaction->error.isValid())
        return QSqlError();

    // The cause travels with the refusal; the transaction's own result keeps the error itself.
    return QSqlError(QStringLiteral("QSqlBuilder::Query"),
                     QStringLiteral("statement not executed, the transaction has already failed: ")
                         + transaction->error.databaseText(),
                     QSqlError::TransactionError, transaction->error.nativeErrorCode());
}

QSqlError QueryContext::recordFailure(const QSqlError& error)
{
    m_lastError = error;
    if (!m_lastError.isValid())
        return m_lastError;

    if (TransactionScope* const transaction = transactions.value(m_DB.connectionName()))
        if (!transaction->error.isValid())
            transaction->error = m_lastError;

    return m_lastError;
}

QString QueryContext::connectionProblem() const
{
    if (!m_DB.isValid())
        return QStringLiteral("database connection is invalid");

    const QString affinity = threadProblem(m_DB);
    if (!affinity.isNull())
        return affinity;

    if (!m_DB.isOpen())
        return QStringLiteral("database connection is not open");

    return QString();
}

QSqlError QueryContext::connectionError() const
{
    const QString problem = connectionProblem();
    if (problem.isNull())
        return QSqlError();

    return QSqlError(QStringLiteral("QSqlBuilder::Query"), problem, QSqlError::ConnectionError);
}

bool QueryContext::checkConnection()
{
    m_lastError = connectionError();
    return !m_lastError.isValid();
}

bool QueryContext::refuseStatement()
{
    if (const QSqlError refused = transactionFailure(); refused.isValid())
    {
        m_lastError = refused;
        return true;
    }

    if (checkConnection())
        return false;

    recordFailure(m_lastError);
    return true;
}

QSqlQuery QueryContext::performSQL(const QString& sql)
{
    if (refuseStatement())
        return detachedQuery();

    QSqlQuery sqlQuery(m_DB);
    const bool executed = sqlQuery.exec(sql);

    if (QueryContext::LOG_QUERIES.load(std::memory_order_relaxed))
        qDebug() << sqlQuery.lastQuery();

    recordFailure(executed ? sqlQuery.lastError()
                           : callFailure(sqlQuery.lastError(), QSqlError::StatementError,
                                         QStringLiteral("Could not execute statement")));
    return sqlQuery;
}

QSqlQuery QueryContext::performSQL(const QString& sql, const QVariantList& bindings)
{
    if (refuseStatement())
        return detachedQuery();

    QSqlQuery sqlQuery(m_DB);
    if (!sqlQuery.prepare(sql))
    {
        recordFailure(callFailure(sqlQuery.lastError(), QSqlError::StatementError,
                                  QStringLiteral("Could not prepare statement")));
        return sqlQuery;
    }

    for (const QVariant& value : bindings)
        sqlQuery.addBindValue(value);

    const bool executed = sqlQuery.exec();

    // the SQL template alone: the bound values are not logged
    if (QueryContext::LOG_QUERIES.load(std::memory_order_relaxed))
        qDebug() << sqlQuery.lastQuery();

    recordFailure(executed ? sqlQuery.lastError()
                           : callFailure(sqlQuery.lastError(), QSqlError::StatementError,
                                         QStringLiteral("Could not execute statement")));
    return sqlQuery;
}

QSqlBuilderInternal::PreparedResult QueryContext::performCompiled(
    const QSqlBuilder::CompilationResult& compilation, ResultColumns columns)
{
    using namespace QSqlBuilder;
    using namespace QSqlBuilderInternal;
    using Status = PreparedResult::Status;

    if (const QSqlError refused = transactionFailure(); refused.isValid())
        return {Status::TransactionFailed, m_lastError = refused};

    if (const auto* error = std::get_if<CompileError>(&compilation))
        return {Status::CompileError, recordFailure(
            QSqlError(QStringLiteral("QSqlBuilder::Query"), error->message, QSqlError::StatementError))};

    if (!checkConnection())
        return {Status::ConnectionError, recordFailure(m_lastError)};

    const auto& statement = std::get<CompiledQuery>(compilation);
    QSqlQuery query(m_DB);
    if (LOG_QUERIES.load(std::memory_order_relaxed))
        qDebug() << statement.sql();

    if (!query.prepare(statement.sql()))
        return {Status::PrepareError, recordFailure(callFailure(query.lastError(), QSqlError::StatementError,
                                                                QStringLiteral("Could not prepare statement")))};

    for (const QVariant& value : statement.bindings())
        query.addBindValue(value);

    if (!query.exec())
        return {Status::ExecError, recordFailure(callFailure(query.lastError(), QSqlError::StatementError,
                                                             QStringLiteral("Could not execute statement")))};

    PreparedResult result{Status::Success, QSqlError()};
    if (query.isSelect())
    {
        const QSqlRecord record = query.record();
        QSet<QString> names;
        for (int column = 0; column < record.count(); ++column)
        {
            const QString name = record.fieldName(column);
            if (columns == ResultColumns::UniqueNames)
            {
                if (names.contains(name))
                    return {Status::ExecError, recordFailure(QSqlError(
                        QStringLiteral("QSqlBuilder::Query"),
                        QStringLiteral("Duplicate SELECT result name: %1; use distinct projection aliases").arg(name),
                        QSqlError::StatementError))};
                names.insert(name);
            }
            result.columns.append(name);
        }

        while (query.next())
        {
            QVariantList row;
            row.reserve(record.count());
            for (int column = 0; column < record.count(); ++column)
                row.append(query.value(column));
            result.rows.append(std::move(row));
        }

        recordFailure(query.lastError());
        if (m_lastError.isValid())
            return {Status::ExecError, m_lastError};
    }
    result.rowsAffected = query.numRowsAffected();
    return result;
}

QStringList QueryContext::tableColumnNames(const QString& tableName) const
{
    QStringList result;

    if (!connectionProblem().isNull() || transactionFailure().isValid())
        return result;

    const QSqlRecord columns = m_DB.record(tableName);
    for(int i = 0; i < columns.count(); ++i)
        result << columns.fieldName(i);

    return result;
}

QString QueryContext::primaryKeyName(const QString& tableName) const
{
    if (!connectionProblem().isNull() || transactionFailure().isValid())
        return {};
    return m_DB.primaryIndex(tableName).fieldName(0);
}

/**********************************************************************************/

Query::Query(const QSqlDatabase& db, const QString& tableName, const QString& pkey)
    : impl(QueryContext::borrowed(db)), m_tableName(tableName), m_primaryKey(pkey)
{ }

Query::Query(const QSqlDatabase& db, QSqlBuilder::Dialect dialect, const QString& tableName, const QString& pkey)
    : impl(QueryContext::borrowed(db, dialect)), m_tableName(tableName), m_primaryKey(pkey)
{ }

Query::Query(const QString& tableName, const QString& pkey)
    : impl(QueryContext::owned()), m_tableName(tableName), m_primaryKey(pkey)
{ }

Query::~Query() = default;

Query::Query(Query&&) noexcept = default;
Query& Query::operator=(Query&&) noexcept = default;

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
    QueryContext::LOG_QUERIES.store(enabled, std::memory_order_relaxed);
}

QSqlQuery Query::performSQL(const QString& sql) const &
{
    return contextOf(this)->performSQL(sql);
}

QSqlQuery Query::performSQL(const QString& sql, const QVariantList& bindings) const &
{
    return contextOf(this)->performSQL(sql, bindings);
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
    contextOf(this);
    return m_tableName;
}

QString Query::primaryKeyName() const
{
    const auto context = contextOf(this);
    return m_primaryKey.isEmpty() ? context->primaryKeyName(m_tableName) : m_primaryKey;
}

QStringList Query::columnNames() const
{
    return tableColumnNames(m_tableName);
}

QStringList Query::tableColumnNames(const QString& tableName) const
{
    return contextOf(this)->tableColumnNames(tableName);
}

Selector Query::select(const QStringList& fields) const
{
    return Selector(this, fields);
}

Selector Query::select(QSqlBuilder::TableRef table, QList<QSqlBuilder::Projection> fields) const
{
    return Selector(this, std::move(table), std::move(fields));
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

QSqlBuilder::TransactionResult Query::withTransaction(std::function<void()>&& operations)
{
    using QSqlBuilder::TransactionResult;
    using Status = QSqlBuilder::TransactionStatus;

    // Kept alive across the callback: on this very thread it may move or
    // reassign this Query, dropping the last reference to the context whose
    // transaction still has to be finalized here, on the connection it
    // started on.
    const std::shared_ptr<QueryContext> context = contextOf(this);
    QSqlDatabase db = context->m_DB;

    const auto notBegun = [context](const QSqlError& error) {
        context->m_lastError = error;
        return TransactionResult{Status::BeginFailed, error, QSqlError()};
    };

    if (const QSqlError connectionError = context->connectionError(); connectionError.isValid())
        return notBegun(connectionError);

    // Refused here rather than left to the engine: SQLite fails the inner BEGIN,
    // PostgreSQL lets the inner COMMIT commit the outer transaction as well.
    // The refusal is reported to the inner caller; it is no operation failure
    // of the enclosing transaction.
    if (context->transactionActive())
        return notBegun(QSqlError(QStringLiteral("QSqlBuilder::Query"),
                                  QStringLiteral("the connection is already in a transaction started on this thread"),
                                  QSqlError::TransactionError));

    if (!db.transaction())
        return notBegun(callFailure(db.lastError(), QSqlError::TransactionError,
                                    QStringLiteral("Could not begin transaction")));

    TransactionScope transaction(db);

    std::exception_ptr thrown;
    try
    {
        std::move(operations)();
    }
    catch (...)
    {
        thrown = std::current_exception();
    }

    // COMMIT or ROLLBACK, or why it could not be done: the connection may have
    // been closed, removed or handed to another thread inside the callback
    const auto finish = [context, &db](bool commit) -> QSqlError {
        if (const QSqlError connectionError = context->connectionError(); connectionError.isValid())
            return connectionError;

        const bool done = commit ? db.commit() : db.rollback();
        return done ? QSqlError()
                    : callFailure(db.lastError(), QSqlError::TransactionError,
                                  commit ? QStringLiteral("Could not commit transaction")
                                         : QStringLiteral("Could not roll back transaction"));
    };

    if (thrown)
    {
        const QSqlError rollbackError = finish(false);
        if (rollbackError.isValid())
        {
            // no result to carry it: the callback's own exception is what propagates
            context->m_lastError = rollbackError;
            qWarning("ROLLBACK failed after an exception: %s", qPrintable(rollbackError.text()));
        }
        std::rethrow_exception(thrown);
    }

    if (transaction.error.isValid())
    {
        const QSqlError rollbackError = finish(false);
        context->m_lastError = transaction.error;
        return TransactionResult{rollbackError.isValid() ? Status::RollbackFailed : Status::RolledBack,
                                 transaction.error, rollbackError};
    }

    const QSqlError commitError = finish(true);
    if (!commitError.isValid())
        return TransactionResult{Status::Committed, QSqlError(), QSqlError()};

    // SQLite keeps the transaction open after a failed COMMIT
    const QSqlError rollbackError = finish(false);
    context->m_lastError = commitError;
    return TransactionResult{Status::CommitFailed, commitError, rollbackError};
}

bool Query::transact(std::function<void()>&& operations)
{
    return withTransaction(std::move(operations)).committed();
}
