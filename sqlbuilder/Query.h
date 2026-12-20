#pragma once

#include <memory>
#include <functional>
#include <QStringList>

#include "Where.h"

QT_FORWARD_DECLARE_CLASS(QSqlDatabase)
QT_FORWARD_DECLARE_CLASS(QSqlQuery)
QT_FORWARD_DECLARE_CLASS(QSqlError)

// internal execution context shared with the generators (QueryContext.h)
struct QueryContext;

QT_FORWARD_DECLARE_CLASS(Selector)
QT_FORWARD_DECLARE_CLASS(Inserter)
QT_FORWARD_DECLARE_CLASS(Deleter)
QT_FORWARD_DECLARE_CLASS(Updater)

/*!
 * \brief The Query class
 * is the prime class, that manages everything and creates query classes.
 * It binds a database connection to a target table, performs SQL and provides
 * access to all the other rvalue-only generators. They are rvalue-only,
 * because reusing them is undefined in terms of common sense, but you can reuse this Query class.
 * It is supposed that all tables have primary key, not that it won't work without those, but the classes were
 * tesed on the data where they exist, use-case was the similar.
 *
 * Connections come two ways:
 * - Query(db, table) borrows the caller's connection. It is never opened, closed
 *   or removed here, any number of Query objects may use it and it outlives them
 *   all. This is the recommended form.
 * - Query(table) opens a private connection from Config and owns it: the connection
 *   is closed and removed once the Query and everything created from it are gone.
 *   Kept for source compatibility with the legacy API, where every Query object
 *   shared one process-wide connection and each destructor closed it.
 *
 * Generators keep the execution context alive, not the Query object: a builder stored
 * from a temporary Query stays valid. A Query is move-only; a moved-from Query may
 * only be destroyed or assigned to, anything else throws std::logic_error.
 * A Query, like its connection, belongs to the thread it was created in.
 */
class Query
{
    Q_DISABLE_COPY(Query)
public:
    /*!
     * \brief Query     -- binds the caller's connection to tableName
     * \param db        -- a valid, open connection; it is borrowed and must stay open
     *                     while the Query and the generators created from it are used
     * \param tableName -- name of the table to be used in the current set of queries
     * \param pkey      -- primary key name, in case Qt will not be able to determine it
     * \throws std::invalid_argument if db is invalid or not open
     * \throws std::runtime_error if db belongs to another thread
     */
    Query(const QSqlDatabase& db, const QString& tableName = QString(), const QString& pkey = QString());

    /*!
     * \brief Query     -- legacy constructor: opens a private connection from Config
     *                     and owns it until destruction
     * \param tableName -- name of the table to be used in the current set of queries
     * \param pkey      -- primary key name, in case Qt will not be able to determine it
     * \throws std::runtime_error if database was not opened
     */
    Query(const QString& tableName = QString(), const QString& pkey = QString());

    /*!
     * \brief ~Query    -- releases the connection owned by a Config-based Query;
     *                     a borrowed connection is left untouched
     */
    ~Query();

    /*!
     * \brief Query     -- moves the execution context over; the moved-from Query
     *                     keeps no connection and must only be destroyed or assigned to
     */
    Query(Query&&) noexcept;
    Query& operator=(Query&&) noexcept;

    /*!
     * \brief setQueryLoggingEnabled -- globally enables debug logging of SQL queries via qDebug()
     * \param enabled                -- logging enabled/disabled
     */
    static void setQueryLoggingEnabled(bool enabled);

    /*!
     * \brief select    -- creates SELECT query generator
     * \param fields    -- column names in SELECT ... FROM
     * \return          -- select generator
     */
    Selector select(const QStringList& fields = QStringList()) const;

    /*!
     * \brief insert    -- creates INSERT query generator
     * \param fields    -- column names in INSERT INTO tbl (...)
     * \return          -- insert query generator
     */
    Inserter insert(const QStringList& fields) const;

    /*!
     * \brief delete_       -- creates DELETE query generator
     * \param whereClause   -- "WHERE ..." clause (see OP namespace for details)
     * \return              -- delete query generator
     */
    Deleter  delete_(OP::Clause&& whereClause) const;

    /*!
     * \brief update        -- creates UPDATE query generator
     * \param updateValues  -- map of [column : value] to be set
     * \return              -- update query generator
     */
    Updater  update(const QVariantMap& updateValues) const;

    /*!
     * \brief transact      -- executes the given commands in a trancation
     * \param operations    -- some callable, containing queries' execution
     * \return              -- success/failure of the transaction, false with a recorded
     *                         connection error if the connection cannot be used
     */
    bool     transact(std::function<void()>&& operations);

public:
    /*!
     * \brief performSQL -- performs *raw* SQL, because not all use-cases can be covered
     *  in the current library implementation in principle. Also used internally by the generators.
     *  Returns an inactive query and records a connection error when the connection
     *  is invalid, closed or belongs to another thread.
     * \param sql        -- string with SQL query to be executed
     * \return           -- Qt's query object with the state of the query
     */
    QSqlQuery performSQL(const QString& sql) const;

    /*!
     * \brief lastError -- wrapper method for obtaining last error of the last query
     * \return          -- last QSqlQuery's lastError()
     */
    QSqlError lastError() const;

    /*!
     * \brief hasError -- convenience method th check if last query had any errors while executed
     * \return         -- ok/failure
     */
    bool hasError() const;

    /*!
     * \brief tableName -- name of the table, chosen as primary queries' target
     * \return          -- name of the table, of course
     */
    QString tableName() const;

    /*!
     * \brief primaryKeyName -- name of the primary key column, set for the chosen table
     * \return               -- primary key column name
     */
    QString primaryKeyName() const;

    /*!
     * \brief columnNames   -- list of columns' names of the the chosen table
     * \return              -- returns as described above
     */
    QStringList columnNames() const;

    /*!
     * \brief tableColumnNames  -- helper method, can get a list of column's names for arbitrary existing table
     * \param tableName         -- name of the table to be examined
     * \return                  -- returns as supposed, empty if the connection cannot be used
     */
    QStringList tableColumnNames(const QString& tableName) const;

private:
    friend class Selector;
    friend class Inserter;
    friend class Deleter;
    friend class Updater;

    // Throws std::invalid_argument for a null Query, std::logic_error for a moved-from one.
    static std::shared_ptr<QueryContext> contextOf(const Query* query);

    // Null only in a moved-from Query.
    std::shared_ptr<QueryContext> impl;
};
