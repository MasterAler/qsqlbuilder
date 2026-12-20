#pragma once

#include <memory>
#include <QString>

#include "Where.h"
QT_FORWARD_DECLARE_CLASS(Query)
struct QueryContext;

/*!
 * \brief The Deleter class
 * is a DELETE SQL query generator. Supports WHERE clauses,
 * should *never* be used as lvalue or constructed manually.
 * Don't clean tables with it, it is possible, but not efficient.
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

    /*!
     * \brief perform   -- executes the generated query
     * \return          -- success/failure of the query (affected rows > 0)
     */
    bool perform() &&;

private:
    struct DeleterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<DeleterPrivate> impl;
};
