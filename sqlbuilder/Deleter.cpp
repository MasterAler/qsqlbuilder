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
    TableRef target;
    std::optional<OP::Clause> where;
    bool allRows = false;
};

Deleter::Deleter(const Query* q, OP::Clause&& whereClause)
    : Deleter(Query::contextOf(q), QSqlBuilder::TableRef(q->m_tableName), std::move(whereClause))
{ }

Deleter::Deleter(TableRef table)
    : impl(new DeleterPrivate{std::move(table)})
{ }

Deleter::Deleter(std::shared_ptr<QueryContext> context, TableRef table)
    : m_context(std::move(context))
    , impl(new DeleterPrivate{std::move(table)})
{ }

Deleter::Deleter(std::shared_ptr<QueryContext> context, TableRef table, OP::Clause&& whereClause)
    : Deleter(std::move(context), std::move(table))
{
    impl->where = std::move(whereClause);
}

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
    // Without where() or allRows() the statement would remove every row of the table
    if (!impl->where && !impl->allRows)
        return QSqlBuilder::CompileError{
            "DELETE without where() targets every row; allRows() allows that"};

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("DELETE FROM "));
    if (const QString problem = ReferenceRenderer::aliasedTargetProblem(impl->target, QStringLiteral("DELETE"));
        !problem.isNull())
        return QSqlBuilder::CompileError{problem};
    sql.append(ReferenceRenderer::table(impl->target, traits.quotes));

    if (impl->where)
    {
        if (impl->where->hasAggregate())
            return QSqlBuilder::CompileError{
                "An aggregate function belongs in having(): a DELETE takes none in its WHERE"};
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));
    }

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
}

QSqlBuilder::ExecutionResult Deleter::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.performCompiled(build());
    return {executed.status, executed.error, executed.rowsAffected};
}
