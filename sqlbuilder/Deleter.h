#pragma once

#include <memory>
#include <QString>

#include "ExecutionResult.h"
#include "Where.h"
QT_FORWARD_DECLARE_CLASS(Query)
struct QueryContext;
namespace QSqlBuilderInternal { struct DialectTraits; }

/*!
 * \brief The Deleter class
 * is a DELETE SQL query generator. Supports WHERE clauses,
 * should *never* be used as lvalue or constructed manually.
 * The clause is mandatory: without where() the statement would remove
 * every row of the table, so it fails to compile until allRows() allows
 * exactly that.
 *
 * Two forms share the class:
 * - the legacy one, \c delete_(clause) or \c Deleter(table, clause): a trusted
 *   SQL target string and the clause given up front (deleting every row takes
 *   an explicit one, such as OP::Clause::trustedSql("1 = 1"));
 * - the structured one, \c delete_(table) or \c Deleter(TableRef): a quoted
 *   table reference, then where() or allRows().
 */
class Deleter
{
    Q_DISABLE_COPY(Deleter)
public:
    /*!
     * \brief Deleter       -- constructs the generator
     * \param q             -- the Query class, that created it. It is only read here: the generator
     *                         keeps a shared execution context, not the Query pointer, and stays
     *                         valid after the Query is destroyed or moved from
     * \param whereClause   -- "WHERE ..." clause (see OP namespace for details)
     */
    Deleter(const Query* q, OP::Clause&& whereClause);
    Deleter(const QString& table, OP::Clause&& whereClause);

    /*!
     * \brief Deleter   -- the structured form for where() and allRows(), compiled offline;
     *                     a Query hands over the connection with delete_(table)
     * \param table      -- the table to delete from; an aliased one fails to build on every dialect
     */
    explicit Deleter(QSqlBuilder::TableRef table);
    ~Deleter();

    Deleter(Deleter&&);
    Deleter& operator=(Deleter&&);

    /*!
     * \brief where     -- "WHERE ..." clause (see OP namespace for details)
     * \param clause    -- some aggregated clause
     * \return          -- this generator as rvalue to be reused
     */
    Deleter where(OP::Clause&& clause) &&;

    /*!
     * \brief allRows    -- allows the DELETE to target every row of the table
     * \return           -- this generator as rvalue to be reused
     * Without it, a DELETE that has no where() fails to compile.
     */
    Deleter allRows() &&;

    QSqlBuilder::CompilationResult build() const;
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const;

    /*!
     * \brief perform   -- executes the generated query
     * \return          -- success/failure of the query (affected rows > 0)
     */
    bool perform() &&;

    /*!
     * \brief execute   -- executes the generated query
     * \return          -- the affected-row count, zero included, or the error
     */
    QSqlBuilder::ExecutionResult execute() &&;

private:
    friend class Query;
    Deleter(const Query* q, QSqlBuilder::TableRef table);
    QSqlBuilder::CompilationResult build(const QSqlBuilderInternal::DialectTraits& traits) const;
    struct DeleterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<DeleterPrivate> impl;
};
