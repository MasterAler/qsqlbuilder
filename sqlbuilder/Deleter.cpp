#include "Deleter.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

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
    return build(m_context ? m_context->dialectTraits() : DialectTraits::standalone(Dialect::PostgreSQL));
}

QSqlBuilder::CompilationResult Deleter::build(Dialect dialect) const
{
    return build(DialectTraits::standalone(dialect));
}

QSqlBuilder::CompilationResult Deleter::build(const DialectTraits& traits) const
{
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("DELETE requires a target table")};

    return SqlFragment::trustedSyntax(QStringLiteral("DELETE FROM %1 WHERE ").arg(impl->table))
        .append(impl->where.render(traits.strictQuotes))
        .append(SqlFragment::trustedSyntax(QStringLiteral(";")))
        .compile(traits);
}

bool Deleter::perform() &&
{
    return std::move(*this).execute().rowsAffected > 0;
}

QSqlBuilder::ExecutionResult Deleter::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.performCompiled(build());
    return {executed.status, executed.error, executed.rowsAffected};
}
