#include "Deleter.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <optional>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Deleter::DeleterPrivate
{
    QString table;                         // the legacy form: a trusted SQL target string
    std::optional<TableRef> target;        // the structured form
    std::optional<OP::Clause> where;
    bool allRows = false;
};

Deleter::Deleter(const Query* q, OP::Clause&& whereClause)
    : m_context(Query::contextOf(q))
    , impl(new DeleterPrivate{q->m_tableName, {}, std::move(whereClause)})
{ }

Deleter::Deleter(const QString& table, OP::Clause&& whereClause)
    : impl(new DeleterPrivate{table, {}, std::move(whereClause)})
{ }

Deleter::Deleter(TableRef table)
    : impl(new DeleterPrivate{{}, std::move(table)})
{ }

Deleter::Deleter(const Query* q, TableRef table)
    : m_context(Query::contextOf(q))
    , impl(new DeleterPrivate{{}, std::move(table)})
{ }

Deleter::~Deleter() = default;
Deleter::Deleter(Deleter&&) = default;
Deleter& Deleter::operator=(Deleter&&) = default;

Deleter Deleter::where(OP::Clause&& clause) &&
{
    impl->where = std::move(clause);
    return std::move(*this);
}

Deleter Deleter::allRows() &&
{
    impl->allRows = true;
    return std::move(*this);
}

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
    // The legacy form has its clause from the constructor; the structured one takes
    // where() or allRows(), and without either it would remove every row of the table
    if (!impl->where && !impl->allRows)
        return QSqlBuilder::CompileError{QStringLiteral(
            "DELETE without where() targets every row; allRows() allows that")};

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("DELETE FROM "));
    if (impl->target)
    {
        if (const QString problem = ReferenceRenderer::aliasedTargetProblem(*impl->target, QStringLiteral("DELETE"));
            !problem.isNull())
            return QSqlBuilder::CompileError{problem};
        sql.append(ReferenceRenderer::table(*impl->target, traits.quotes));
    }
    else
    {
        if (impl->table.trimmed().isEmpty())
            return QSqlBuilder::CompileError{QStringLiteral("DELETE requires a target table")};
        sql.append(SqlFragment::trustedSyntax(impl->table));
    }

    if (impl->where)
    {
        if (impl->where->hasAggregate())
            return QSqlBuilder::CompileError{QStringLiteral(
                "An aggregate function belongs in having(): a DELETE takes none in its WHERE")};
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));
    }

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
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
