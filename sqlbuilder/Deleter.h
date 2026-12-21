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
 * The clause is mandatory: deleting every row takes an explicit
 * one, such as OP::Clause::trustedSql("1 = 1").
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
    ~Deleter();

    Deleter(Deleter&&);
    Deleter& operator=(Deleter&&);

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
    QSqlBuilder::CompilationResult build(const QSqlBuilderInternal::DialectTraits& traits) const;
    struct DeleterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<DeleterPrivate> impl;
};
