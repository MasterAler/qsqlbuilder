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
 * It represents the caller's open connection, executes raw SQL and provides
 * access to all the other rvalue-only generators. Each operation names its
 * own table. They are rvalue-only,
 * because reusing them is undefined in terms of common sense, but you can reuse this Query class.
 *
 * Generators keep the execution context alive, not the Query object: a builder stored
 * from a temporary Query stays valid. A Query is move-only; a moved-from Query may
 * only be destroyed or assigned to, anything else throws std::logic_error.
 * A Query, like its connection, belongs to the thread it was created in, and every
 * operation from another thread fails with a connection error.
 */
class Query
{
    Q_DISABLE_COPY(Query)
public:
    /*!
     * \brief Query     -- represents the caller's connection
     * \param db        -- a valid, open connection; it is borrowed and must stay open
     *                     while the Query and the generators created from it are used
     * \throws std::invalid_argument if db is invalid, closed or its dialect cannot be resolved
     * \throws std::runtime_error if the driver of db belongs to another thread
     *                     or its thread is already gone
     */
    Query(const QSqlDatabase& db);
    Query(const QSqlDatabase& db, QSqlBuilder::Dialect dialect);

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
     * \param table     -- the table to read; the string is one identifier
     * \param fields    -- column names in SELECT ... FROM, one identifier each
     * \return          -- select generator
     */
    Selector select(const QString& table, const QStringList& fields) const;
    Selector select(QSqlBuilder::TableRef table, QList<QSqlBuilder::Projection> fields) const;
    Selector selectAll(const QString& table) const;
    Selector selectAll(QSqlBuilder::TableRef table) const;

    /*!
     * \brief insert    -- creates INSERT query generator
     * \param table     -- the table to write; the string is one identifier
     * \param fields    -- column names in INSERT INTO tbl (...), one identifier each
     * \return          -- insert query generator
     */
    Inserter insert(const QString& table, const QStringList& fields) const;
    Inserter insert(QSqlBuilder::TableRef table, QList<QSqlBuilder::ColumnRef> fields) const;

    // A typed INSERT into `table` of the declared columns, in the order given: values() then
    // takes one value per column, by the rules of the column's comparisons, and sqlNull.
    // A declared table stands in for its TableRef. A template: a braced list deduces nothing,
    // so insert("table", {"name"}) keeps finding the QStringList form alone.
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
                      "For plain names use insert(\"table\", {\"name\"})");
        return {};
    }

    // A column that is no Column<T> (Column.h), or a table that is no table reference.
    template <typename Table, typename... Columns,
              std::enable_if_t<QSqlBuilderInternal::notTypedInsert<Table, Columns...>, int> = 0>
    QSqlBuilderInternal::Rejected insert(Table&&, const Columns&...) const
    {
        static_assert(QSqlBuilderInternal::AlwaysFalse<Table, Columns...>::value,
                      "insert(table, columns...) takes a TableRef or a declared table and its Column<T> "
                      "members (Column.h). For dynamic columns use insert(table, {table[\"name\"]})");
        return {};
    }

    /*!
     * \brief deleteFrom  -- creates DELETE query generator for `table`; the string is one identifier
     * \return            -- delete generator: it takes where() or allRows()
     */
    Deleter deleteFrom(const QString& table) const;
    Deleter deleteFrom(QSqlBuilder::TableRef table) const;

    // A structured DELETE from `table`: a quoted table reference, then where() or
    // allRows(). A declared table stands in for its TableRef.
    template <typename Table, typename = std::enable_if_t<std::is_convertible_v<Table&&, QSqlBuilder::TableRef>>>
    Deleter delete_(Table&& table) const
    {
        QSqlBuilder::TableRef target = std::forward<Table>(table);
        return deleteFrom(std::move(target));
    }

    // An UPDATE of `table`, one identifier: set(column, value) assignments in call order,
    // then where() or allRows(). A declared table stands in for its TableRef.
    template <typename Table, std::enable_if_t<std::is_convertible_v<Table&&, QSqlBuilder::TableRef> ||
                                              std::is_convertible_v<Table&&, QString>, int> = 0>
    Updater update(Table&& table) const
    {
        if constexpr (std::is_convertible_v<Table&&, QSqlBuilder::TableRef>)
        {
            QSqlBuilder::TableRef target = std::forward<Table>(table);
            return Updater(contextOf(this), std::move(target));
        }
        else
            return Updater(contextOf(this), QSqlBuilder::TableRef(std::forward<Table>(table)));
    }

    /*!
     * \brief transact    -- runs the operations inside a transaction on this Query's
     *                         connection and reports how it ended
     * \param operations   -- some callable without arguments, named or temporary, with the
     *                         queries' execution in it. It may move or reassign this very
     *                         Query on the same thread: the transaction is committed or
     *                         rolled back on the connection it started on
     * \return            -- Committed, RolledBack, BeginFailed (nothing ran: unusable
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
     * \throws            -- whatever the callback throws, after the rollback; a ROLLBACK
     *                         that fails on the way is recorded as lastError() and warned about
     */
    QSqlBuilder::TransactionResult transact(std::function<void()> operations);

public:
    /*!
     * \brief executeSql -- performs *raw* SQL, because not all use-cases can be covered
     *  in the current library implementation in principle.
     *  Only a named Query performs raw SQL: the returned QSqlQuery is bound to the
     *  caller-owned connection. Finish using the cursor while the Query is alive
     *  and the connection is open. The deleted rvalue overload enforces this
     *  restriction on MSVC as well.
     *  When the connection is invalid, closed or belongs to another thread, returns
     *  a query detached from every connection (a later exec() on it is refused)
     *  and records a connection error.
     * \param sql        -- string with SQL query to be executed
     * \return           -- Qt's query object with the state of the query
     */
    QSqlQuery executeSql(const QString& sql) const &;
    QSqlQuery executeSql(const QString& sql) const && = delete;

    /*!
     * \brief executeSql -- the same, with the values bound instead of being part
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
    QSqlQuery executeSql(const QString& sql, const QVariantList& bindings) const &;
    QSqlQuery executeSql(const QString& sql, const QVariantList& bindings) const && = delete;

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

template <typename Table, typename... Columns,
          std::enable_if_t<QSqlBuilderInternal::typedInsert<Table, Columns...>, int>>
QSqlBuilder::TypedInserter<typename Columns::value_type...>
Query::insert(Table&& table, const Columns&... columns) const
{
    const QSqlBuilder::TableRef target = std::forward<Table>(table);
    return QSqlBuilder::TypedInserter<typename Columns::value_type...>(
        contextOf(this), target, QSqlBuilderInternal::references(columns...));
}
