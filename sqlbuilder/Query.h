#pragma once

#include <memory>
#include <functional>
#include <QStringList>
#include <QVariantList>
#include <type_traits>
#include <utility>

#include "Dialect.h"
#include "TransactionResult.h"
#include "Where.h"
// complete: update(table) and delete_(table) are templates and return these by value
#include "Deleter.h"
#include "Updater.h"
// the typed insert(table, columns...): its builder templates return by value too
#include "TypedInserter.h"

QT_FORWARD_DECLARE_CLASS(QSqlDatabase)
QT_FORWARD_DECLARE_CLASS(QSqlQuery)
QT_FORWARD_DECLARE_CLASS(QSqlError)

// internal execution context shared with the generators (QueryContext.h)
struct QueryContext;

QT_FORWARD_DECLARE_CLASS(Selector)
QT_FORWARD_DECLARE_CLASS(Inserter)

/*!
 * \brief The Query class
 * is the prime class, that manages everything and creates query classes.
 * It binds a database connection to a target table, performs SQL and provides
 * access to all the other rvalue-only generators. They are rvalue-only,
 * because reusing them is undefined in terms of common sense, but you can reuse this Query class.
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
 * A Query, like its connection, belongs to the thread it was created in, and every
 * operation from another thread fails with a connection error. Use it there and, for
 * the Config form, destroy it (and the builders created from it) there as well: the
 * owned connection is closed and removed by the thread that releases the last reference.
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
     * \param pkey      -- trusted RETURNING expression for legacy INSERT perform(); on SQL Server,
     *                     which uses OUTPUT INSERTED, a key column name. When omitted, perform()
     *                     discovers the first primary key column.
     * \throws std::invalid_argument if db is invalid, closed or its dialect cannot be resolved
     * \throws std::runtime_error if the driver of db belongs to another thread
     *                     or its thread is already gone
     */
    Query(const QSqlDatabase& db, const QString& tableName = QString(), const QString& pkey = QString());
    Query(const QSqlDatabase& db, QSqlBuilder::Dialect dialect,
          const QString& tableName = QString(), const QString& pkey = QString());

    /*!
     * \brief Query     -- legacy constructor: opens a private connection from Config
     *                     and owns it until destruction
     * \param tableName -- name of the table to be used in the current set of queries
     * \param pkey      -- trusted RETURNING expression for legacy INSERT perform(); on SQL Server,
     *                     which uses OUTPUT INSERTED, a key column name. When omitted, perform()
     *                     discovers the first primary key column.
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
    // Compile an explicit source and projection without schema metadata.
    Selector select(QSqlBuilder::TableRef table, QList<QSqlBuilder::Projection> fields) const;

    /*!
     * \brief insert    -- creates INSERT query generator
     * \param fields    -- column names in INSERT INTO tbl (...)
     * \return          -- insert query generator
     */
    Inserter insert(const QStringList& fields) const;

    // A typed INSERT into `table` of the declared columns, in the order given: values() then
    // takes one value per column, by the rules of the column's comparisons, and sqlNull.
    // A declared table stands in for its TableRef. A template: a braced list deduces nothing,
    // so insert({"name"}) keeps finding the QStringList form alone.
    template <typename Table, typename... Columns,
              std::enable_if_t<QSqlBuilderInternal::typedInsert<Table, Columns...>, int> = 0>
    QSqlBuilder::TypedInserter<typename Columns::value_type...> insert(Table&& table, const Columns&... columns) const;

    // No column: the arity is known here.
    template <typename Table, typename... Columns,
              std::enable_if_t<QSqlBuilderInternal::typedInsertWithoutColumns<Table, Columns...>, int> = 0>
    QSqlBuilderInternal::Rejected insert(Table&&, const Columns&...) const
    {
        static_assert(QSqlBuilderInternal::AlwaysFalse<Table>::value,
                      "insert(table, columns...) names at least one column: insert(u, u.name). "
                      "For plain names use insert({\"name\"})");
        return {};
    }

    // A column that is no Column<T> (Column.h), or a table that is no table reference.
    template <typename Table, typename... Columns,
              std::enable_if_t<QSqlBuilderInternal::notTypedInsert<Table, Columns...>, int> = 0>
    QSqlBuilderInternal::Rejected insert(Table&&, const Columns&...) const
    {
        static_assert(QSqlBuilderInternal::AlwaysFalse<Table, Columns...>::value,
                      "insert(table, columns...) takes a TableRef or a declared table and its Column<T> "
                      "members (Column.h). For plain names use insert({\"name\"})");
        return {};
    }

    /*!
     * \brief delete_       -- creates DELETE query generator over the Query's table
     * \param whereClause   -- "WHERE ..." clause (see OP namespace for details)
     * \return              -- delete query generator
     */
    Deleter  delete_(OP::Clause&& whereClause) const;

    // A structured DELETE from `table`: a quoted table reference, then where() or
    // allRows(). A declared table stands in for its TableRef.
    template <typename Table, typename = std::enable_if_t<std::is_convertible_v<Table&&, QSqlBuilder::TableRef>>>
    Deleter delete_(Table&& table) const
    {
        const QSqlBuilder::TableRef target = std::forward<Table>(table);
        return Deleter(this, target);
    }

    /*!
     * \brief update        -- creates UPDATE query generator over the Query's table
     * \param updateValues  -- map of [column : value] to be set
     * \return              -- update query generator
     */
    Updater  update(const QVariantMap& updateValues) const;

    // A structured UPDATE of `table`: set(column, value) assignments in call order,
    // then where() or allRows(). A declared table stands in for its TableRef.
    // A template, delete_(table) too: a braced list deduces nothing, so
    // update({{"column", value}}) keeps finding the QVariantMap form alone, where a
    // TableRef parameter beside it is ambiguous on MSVC.
    template <typename Table, typename = std::enable_if_t<std::is_convertible_v<Table&&, QSqlBuilder::TableRef>>>
    Updater update(Table&& table) const
    {
        const QSqlBuilder::TableRef target = std::forward<Table>(table);
        return Updater(this, target);
    }

    /*!
     * \brief withTransaction -- runs the operations inside a transaction on this Query's
     *                         connection and reports how it ended
     * \param operations      -- some callable, containing queries' execution. It may move or
     *                         reassign this very Query on the same thread: the transaction is
     *                         committed or rolled back on the connection it started on
     * \return                -- Committed, RolledBack, BeginFailed (nothing ran: unusable
     *                         connection, failed BEGIN or a nested call, which is refused on
     *                         every database), CommitFailed or RollbackFailed; the deciding
     *                         failure is also recorded as lastError()
     * Every operation that fails on the connection during the call decides the outcome,
     *                         through whichever Query or builder retained from a temporary it
     *                         ran: compilation, connection, prepare and execution failures all
     *                         count, also a driver call that fails without reporting an error.
     *                         The first one is TransactionResult::error and rolls the transaction
     *                         back. From then on nothing more is sent to the driver on that
     *                         connection, raw SQL included: an engine may end the transaction
     *                         by itself, and a statement sent afterwards would persist outside
     *                         it. Each further operation fails with a transaction error naming
     *                         that cause (ExecutionResult::Status::TransactionFailed). Operations
     *                         on other connections, a caller's own QSqlQuery and a transaction
     *                         begun outside the library are not seen.
     * \throws                -- whatever the callback throws, after the rollback; a ROLLBACK
     *                         that fails on the way is recorded as lastError() and warned about
     */
    QSqlBuilder::TransactionResult withTransaction(std::function<void()>&& operations);

    /*!
     * \brief transact      -- compatibility form of withTransaction()
     * \param operations    -- the same callable, with the same guarantees
     * \return              -- whether the transaction was committed; lastError() says why it was not
     */
    bool     transact(std::function<void()>&& operations);

public:
    /*!
     * \brief performSQL -- performs *raw* SQL, because not all use-cases can be covered
 *  in the current library implementation in principle.
     *  Only a named Query performs raw SQL: the returned QSqlQuery is bound to the
     *  connection and keeps neither this Query nor a Config-owned connection alive,
     *  so it must not outlive them. A temporary Query is refused at compile time
     *  (MSVC does not enforce the lvalue qualifier on its own, hence the deleted overload).
     *  When the connection is invalid, closed or belongs to another thread, returns
     *  a query detached from every connection (a later exec() on it is refused)
     *  and records a connection error.
     * \param sql        -- string with SQL query to be executed
     * \return           -- Qt's query object with the state of the query
     */
    QSqlQuery performSQL(const QString& sql) const &;
    QSqlQuery performSQL(const QString& sql) const && = delete;

    /*!
     * \brief performSQL -- the same, with the values bound instead of being part
     *  of the SQL: the statement is prepared, each QVariant is bound, in order, to
     *  one of its positional placeholders (`?`, as the compiled statements get
     *  them), and it is executed. The connection, the transaction and the
     *  lifetime of the returned query are those of the overload above. The SQL is
     *  trusted and not parsed, as there, and should be one statement; a NULL is
     *  bound as the QVariant says, so give it the type of its column. A failed
     *  prepare() or exec() is recorded like any other failure: lastError() has
     *  it, a transaction takes it as a failure, and the returned query is not
     *  active.
     * \param sql        -- string with SQL query to be executed
     * \param bindings   -- one value per placeholder, in placeholder order
     * \return           -- Qt's query object with the state of the query
     */
    QSqlQuery performSQL(const QString& sql, const QVariantList& bindings) const &;
    QSqlQuery performSQL(const QString& sql, const QVariantList& bindings) const && = delete;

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
    QString m_tableName;
    QString m_primaryKey;
};

template <typename Table, typename... Columns,
          std::enable_if_t<QSqlBuilderInternal::typedInsert<Table, Columns...>, int>>
QSqlBuilder::TypedInserter<typename Columns::value_type...>
Query::insert(Table&& table, const Columns&... columns) const
{
    const QSqlBuilder::TableRef target = std::forward<Table>(table);
    return QSqlBuilder::TypedInserter<typename Columns::value_type...>(
        contextOf(this), target, QSqlBuilderInternal::references(columns...));
}
