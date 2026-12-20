#pragma once

#include <memory>
#include <QString>
#include <QStringList>
#include <QSqlDatabase>
#include <QSqlError>

QT_FORWARD_DECLARE_CLASS(QSqlQuery)

/*!
 * \brief The QueryContext struct
 * is the execution context shared by a Query and every generator created from
 * it: the connection, the metadata of the target table and the last error.
 * Generators hold a shared_ptr to the context instead of a Query pointer,
 * so a stored builder never dangles after its Query is destroyed or moved from.
 * Internal helper: not part of the public API.
 *
 * Ownership of the connection is fixed at creation:
 * - owned():    a private connection opened from Config, closed and removed
 *               when the last reference to the context goes away;
 * - borrowed(): the caller's connection, which is never opened, closed or
 *               removed here.
 * Like a QSqlDatabase connection, a context is used from one thread only.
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
    static std::shared_ptr<QueryContext> owned(const QString& tableName, const QString& pkey);

    /*!
     * \brief borrowed  -- uses the caller's open connection without taking ownership
     * \throws std::invalid_argument if db is invalid or not open
     * \throws std::runtime_error if db belongs to another thread
     */
    static std::shared_ptr<QueryContext> borrowed(const QSqlDatabase& db, const QString& tableName, const QString& pkey);

    /*!
     * \brief performSQL -- executes raw SQL on the connection and records the error.
     * A connection that is invalid, closed or bound to another thread fails here
     * before any driver is touched, returning an inactive query: a QSqlQuery built
     * from an invalid handle silently falls back to Qt's default connection, and
     * exec() on a closed one fails without setting lastError().
     */
    QSqlQuery performSQL(const QString& sql);

    /*!
     * \brief tableColumnNames -- list of columns of an arbitrary table, empty
     * if the table does not exist or the connection cannot be used
     */
    QStringList tableColumnNames(const QString& tableName) const;

    /*!
     * \brief connectionError -- invalid QSqlError if the connection can be used
     * from the calling thread, a QSqlError::ConnectionError otherwise
     */
    QSqlError connectionError() const;

    QSqlDatabase        m_DB;
    QString             m_tableName;
    QString             m_pkey;
    QStringList         m_columnNames;
    QSqlError           m_lastError;

    static bool LOG_QUERIES;

private:
    QueryContext() = default;

    QString connectionProblem() const;
    void loadTable(const QString& tableName, const QString& pkey);

    // non-empty only for a connection this context created and owns
    QString             m_ownedConnectionName;
};
