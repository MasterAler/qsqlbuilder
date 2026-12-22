#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <QString>
#include <QStringList>
#include <QSqlDatabase>
#include <QSqlError>
#include <QVariantList>
#include <QVersionNumber>

#include "CompiledQuery.h"
#include "DialectTraits.h"
#include "ExecutionResult.h"

QT_FORWARD_DECLARE_CLASS(QSqlQuery)

namespace QSqlBuilderInternal {

struct PreparedResult
{
    using Status = QSqlBuilder::ExecutionResult::Status;

    PreparedResult(Status operationStatus, const QSqlError& operationError)
        : status(operationStatus), error(operationError)
    { }

    Status status;
    QSqlError error;
    QStringList columns;
    QList<QVariantList> rows;
    int rowsAffected = -1;
};

}

/*!
 * \brief The QueryContext struct
 * is the execution context shared by a Query and every generator created from
 * it: the connection and the last error.
 * Generators hold a shared_ptr to the context instead of a Query pointer,
 * so a stored builder never dangles after its Query is destroyed or moved from.
 * Internal helper: not part of the public API.
 *
 * Ownership of the connection is fixed at creation:
 * - owned():    a private connection opened from Config, closed and removed
 *               when the last reference to the context goes away;
 * - borrowed(): the caller's connection, which is never opened, closed or
 *               removed here.
 * Like a QSqlDatabase connection, a context is used from one thread only, the
 * one that created it. A context owning a connection must also be destroyed
 * there (the connection is closed and removed by its destructor); a borrowed
 * one is inert and may be destroyed in any thread.
 */
struct QueryContext
{
    ~QueryContext();

    QueryContext(const QueryContext&) = delete;
    QueryContext& operator=(const QueryContext&) = delete;

    /*!
     * \brief owned     -- opens a private connection from Config
     * \throws std::runtime_error if the connection was not opened
     */
    static std::shared_ptr<QueryContext> owned();

    /*!
     * \brief borrowed  -- uses the caller's open connection without taking ownership.
     *                     Checks validity, then the driver's thread, then the open state:
     *                     driver methods are virtual and only called on a driver that
     *                     lives in the calling thread
     * \throws std::invalid_argument if db is invalid or not open
     * \throws std::runtime_error if the driver belongs to another thread or has no thread left
     */
    static std::shared_ptr<QueryContext> borrowed(const QSqlDatabase& db,
        std::optional<QSqlBuilder::Dialect> dialect = std::nullopt);

    static QueryContext& forExecution(QueryContext* context);

    QSqlBuilderInternal::DialectTraits dialectTraits() const;
    QSqlBuilderInternal::DialectTraits versionedDialectTraits() const;

    /*!
     * \brief transactionActive -- whether this thread runs a Query::withTransaction()
     * on the context's connection right now
     */
    bool transactionActive() const;

    /*!
     * \brief transactionFailure -- the failure an operation reports when the transaction
     * on the context's connection has already failed; an invalid error otherwise.
     * Once a transaction has failed, nothing more is sent to the driver on its
     * connection: an engine may end the transaction by itself (SQLite does for
     * some errors), and a statement sent afterwards would run, and persist, outside it.
     */
    QSqlError transactionFailure() const;

    /*!
     * \brief performSQL -- executes raw SQL on the connection and records the error.
     * A connection that is invalid, closed or bound to another thread fails here
     * before any driver is touched and returns a query detached from every
     * connection (a later exec() on it is refused): a QSqlQuery built from an
     * invalid handle silently falls back to Qt's default connection, and exec()
     * on a closed one fails without setting lastError().
     */
    QSqlQuery performSQL(const QString& sql);

    /*!
     * \brief performSQL -- the same, prepared: the SQL goes to prepare() as it
     * is, placeholders included, and every QVariant is bound in order, as the
     * compiled statements are. A failed prepare() or exec() is recorded like
     * any other failure, and the returned query is not active.
     */
    QSqlQuery performSQL(const QString& sql, const QVariantList& bindings);

    enum class ResultColumns { Ordered, UniqueNames };
    QSqlBuilderInternal::PreparedResult performCompiled(
        const QSqlBuilder::CompilationResult& compilation, ResultColumns columns = ResultColumns::Ordered);

    /*!
     * \brief tableColumnNames -- list of columns of an arbitrary table, empty
     * if the table does not exist or the connection cannot be used
     */
    QStringList tableColumnNames(const QString& tableName) const;
    QString primaryKeyName(const QString& tableName) const;

    /*!
     * \brief connectionError -- invalid QSqlError if the connection can be used
     * from the calling thread, a QSqlError::ConnectionError otherwise
     */
    QSqlError connectionError() const;
    bool checkConnection();

    QSqlDatabase        m_DB;
    QSqlError           m_lastError;

    // atomic: workers may log while the flag is reconfigured
    static std::atomic<bool> LOG_QUERIES;

private:
    QueryContext() = default;

    QString connectionProblem() const;
    void resolveDialect(std::optional<QSqlBuilder::Dialect> dialect);

    // Whether raw SQL must stay off the driver: the transaction on the
    // connection has already failed, or the connection cannot be used from
    // here. The reason is recorded either way.
    bool refuseStatement();

    // Stores the error of the operation that just failed and hands it to the
    // transaction running on the connection, if any
    QSqlError recordFailure(const QSqlError& error);

    // non-empty only for a connection this context created and owns
    QString             m_ownedConnectionName;
    QSqlBuilder::Dialect m_dialect;
    bool m_canProbeSQLite = false;
    mutable QVersionNumber m_sqliteVersion;
};

/*!
 * \brief The TransactionScope struct
 * is the failure record of one transaction. While it exists, every operation
 * that fails on its connection in its thread is reported to it, whichever
 * QueryContext ran it, so that the transaction decides on the first failure
 * and never on the last error a context happens to hold. Created by
 * Query::withTransaction() once BEGIN succeeded, destroyed when it ends.
 * Internal helper: not part of the public API.
 */
struct TransactionScope
{
    explicit TransactionScope(const QSqlDatabase& db);
    ~TransactionScope();

    TransactionScope(const TransactionScope&) = delete;
    TransactionScope& operator=(const TransactionScope&) = delete;

    // the first failure reported on the connection; invalid while all went well
    QSqlError error;

private:
    QString m_connectionName;
};
