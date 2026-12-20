#include "Deleter.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <utility>

using QSqlBuilderInternal::SqlFragment;

struct Deleter::DeleterPrivate
{
    QString table;
    OP::Clause where;
};

Deleter::Deleter(const Query* q, OP::Clause&& whereClause)
    : m_context(Query::contextOf(q))
    , impl(new DeleterPrivate{q->m_tableName, std::move(whereClause)})
{ }

Deleter::Deleter(const QString& table, OP::Clause&& whereClause)
    : impl(new DeleterPrivate{table, std::move(whereClause)})
{ }

Deleter::~Deleter() = default;
Deleter::Deleter(Deleter&&) = default;
Deleter& Deleter::operator=(Deleter&&) = default;

QSqlBuilder::CompilationResult Deleter::build() const
{
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("DELETE requires a target table")};

    return SqlFragment::trustedSyntax(QStringLiteral("DELETE FROM %1 WHERE ").arg(impl->table))
        .append(impl->where.render())
        .append(SqlFragment::trustedSyntax(QStringLiteral(";")))
        .compile();
}

bool Deleter::perform() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    return context.performCompiled(build()).rowsAffected > 0;
}
