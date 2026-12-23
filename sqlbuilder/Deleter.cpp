#include "Deleter.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <optional>
#include <type_traits>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Deleter::DeleterPrivate
{
    TableRef target;
    std::optional<OP::Clause> where;
    bool allRows = false;

    // The state is what makes Deleter's noexcept moves true; SelectorPrivate::movesWithoutThrowing()
    // says why it is said here
    static constexpr void movesWithoutThrowing()
    {
        static_assert(std::is_nothrow_move_constructible_v<DeleterPrivate>
                          && std::is_nothrow_move_assignable_v<DeleterPrivate>,
                      "a member of the state moves with an exception, and the builder's moves are noexcept");
    }
};

Deleter::Deleter(TableRef table)
    : impl(new DeleterPrivate{std::move(table)})
{ }

Deleter::Deleter(std::shared_ptr<QueryContext> context, TableRef table)
    : m_context(std::move(context))
    , impl(new DeleterPrivate{std::move(table)})
{ }

Deleter::~Deleter() = default;
Deleter::Deleter(Deleter&&) noexcept = default;
Deleter& Deleter::operator=(Deleter&&) noexcept = default;

Deleter Deleter::where(OP::Clause clause) &&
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
    const auto executed = context.executeCompiled(build());
    return {executed.status, executed.error, executed.rowsAffected};
}
