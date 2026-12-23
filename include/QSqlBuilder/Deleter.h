#pragma once

#include <memory>
#include <QString>

#include "ExecutionResult.h"
#include "Where.h"

namespace QSqlBuilder {

namespace detail { struct QueryContext; struct DialectTraits; }

/*!
 * \brief The Deleter class
 * is a DELETE SQL query generator. Supports WHERE clauses,
 * should *never* be used as lvalue or constructed manually.
 * The target is a table reference, rendered as an identifier, then where()
 * or allRows(): without either the statement would remove every row of the
 * table, so it fails to compile until allRows() allows exactly that.
 */
class Deleter
{
    Q_DISABLE_COPY(Deleter)
public:
    /*!
     * \brief Deleter   -- the structured form for where() and allRows(), compiled offline;
     *                     a Query hands over the connection with deleteFrom(table)
     * \param table      -- the table to delete from; an aliased one fails to build on every dialect
     */
    explicit Deleter(QSqlBuilder::TableRef table);
    ~Deleter();

    Deleter(Deleter&&) noexcept;
    Deleter& operator=(Deleter&&) noexcept;

    /*!
     * \brief where     -- "WHERE ..." clause (see OP namespace for details)
     * \param clause    -- some aggregated clause, named or temporary: a named one is copied
     *                     here, and std::move hands it over, leaving it empty
     * \return          -- this generator as rvalue to be reused
     */
    Deleter where(OP::Clause clause) &&;

    /*!
     * \brief allRows    -- allows the DELETE to target every row of the table
     * \return           -- this generator as rvalue to be reused
     * Without it, a DELETE that has no where() fails to compile.
     */
    Deleter allRows() &&;

    QSqlBuilder::CompilationResult build() const;
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const;

    /*!
     * \brief execute   -- executes the generated query
     * \return          -- the affected-row count, zero included, or the error; a count of
     *                     zero is a statement that ran and matched no row, -1 one the driver
     *                     reports no count for
     */
    QSqlBuilder::ExecutionResult execute() &&;

private:
    friend class Query;
    Deleter(std::shared_ptr<detail::QueryContext> context, QSqlBuilder::TableRef table);
    QSqlBuilder::CompilationResult build(const detail::DialectTraits& traits) const;
    struct DeleterPrivate;
    std::shared_ptr<detail::QueryContext> m_context;
    std::unique_ptr<DeleterPrivate> impl;
};

}
