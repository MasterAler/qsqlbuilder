#include "Deleter.h"
#include "Query.h"
#include "QueryContext.h"

#include <QSqlQuery>
#include <QSqlError>

struct Deleter::DeleterPrivate
{
    DeleterPrivate(const std::shared_ptr<QueryContext>& context, OP::Clause&& whereClause)
        : m_context(context)
        , m_where{std::move(whereClause).getSQl()}
    {}

    std::shared_ptr<QueryContext> m_context;
    QString             m_where;
};

const QString Deleter::DELETE_SQL { "DELETE FROM %1 WHERE %2;" };

/***************************************************************************************/

Deleter::Deleter(const Query *q, OP::Clause&& whereClause)
    : impl(new DeleterPrivate(Query::contextOf(q), std::forward<OP::Clause>(whereClause)))
{ }

Deleter::~Deleter()
{ }

Deleter::Deleter(Deleter &&) = default;

bool Deleter::perform() &&
{
    const QString sql = Deleter::DELETE_SQL
                    .arg(impl->m_context->m_tableName)
                    .arg(impl->m_where.isEmpty() ? "True" : impl->m_where);

    QSqlQuery q = impl->m_context->performSQL(sql);
    return q.numRowsAffected() > 0;
}
