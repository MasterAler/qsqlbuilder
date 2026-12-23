#include "Updater.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <optional>
#include <type_traits>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Updater::UpdaterPrivate
{
    TableRef target;
    QList<Assignment> assignments;
    std::optional<OP::Clause> where;
    bool allRows = false;

    // The state is what makes Updater's noexcept moves true; SelectorPrivate::movesWithoutThrowing()
    // says why it is said here
    static constexpr void movesWithoutThrowing()
    {
        static_assert(std::is_nothrow_move_constructible_v<UpdaterPrivate>
                          && std::is_nothrow_move_assignable_v<UpdaterPrivate>,
                      "a member of the state moves with an exception, and the builder's moves are noexcept");
    }
};

Updater::Updater(TableRef table)
    : impl(new UpdaterPrivate{std::move(table)})
{ }

Updater::Updater(std::shared_ptr<QueryContext> context, TableRef table)
    : m_context(std::move(context))
    , impl(new UpdaterPrivate{std::move(table)})
{ }

Updater::~Updater() = default;
Updater::Updater(Updater&&) noexcept = default;
Updater& Updater::operator=(Updater&&) noexcept = default;

Updater Updater::set(const QString& column, const QVariant& value) &&
{
    return std::move(*this).set(ColumnRef(column), value);
}

void Updater::assign(ColumnRef column, QVariant value)
{
    impl->assignments.append(Assignment{std::move(column), std::move(value)});
}

Updater Updater::where(OP::Clause clause) &&
{
    impl->where = std::move(clause);
    return std::move(*this);
}

Updater Updater::allRows() &&
{
    impl->allRows = true;
    return std::move(*this);
}

QSqlBuilder::CompilationResult Updater::build() const
{
    return build(m_context ? m_context->dialectTraits() : DialectTraits::standalone(Dialect::PostgreSQL));
}

QSqlBuilder::CompilationResult Updater::build(Dialect dialect) const
{
    return build(DialectTraits::standalone(dialect));
}

QSqlBuilder::CompilationResult Updater::build(const DialectTraits& traits) const
{
    auto sql = SqlFragment::trustedSyntax(QStringLiteral("UPDATE "));

    if (const QString problem = ReferenceRenderer::aliasedTargetProblem(impl->target, QStringLiteral("UPDATE"));
        !problem.isNull())
        return QSqlBuilder::CompileError{problem};
    if (impl->assignments.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires at least one set()")};

    sql.append(ReferenceRenderer::table(impl->target, traits.quotes));
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(" SET ")));
    QStringList names;
    for (auto assignment = impl->assignments.cbegin(); assignment != impl->assignments.cend(); ++assignment)
    {
        if (const QString problem = ReferenceRenderer::foreignColumnProblem(
                impl->target, assignment->column, QStringLiteral("UPDATE")); !problem.isNull())
            return QSqlBuilder::CompileError{problem};

        // One column assigned twice: SQLite would take the last value in silence, the
        // others refuse the SQL. Which names are the same column is the dialect's call.
        const QString name = ReferenceRenderer::unqualifiedName(assignment->column);
        for (const QString& seen : names)
            if (sameIdentifier(seen, name, traits.identifierCase))
                return QSqlBuilder::CompileError{QStringLiteral("Duplicate SET column: %1").arg(name)};
        names.append(name);

        if (assignment != impl->assignments.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
        sql.append(ReferenceRenderer::identifier({name}, traits.quotes));
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" = ")));
        sql.append(SqlFragment::value(assignment->value));
    }

    if (!impl->where && !impl->allRows)
        return QSqlBuilder::CompileError{
            "UPDATE without where() targets every row; allRows() allows that"};

    if (impl->where)
    {
        if (impl->where->hasAggregate())
            return QSqlBuilder::CompileError{
                "An aggregate function belongs in having(): an UPDATE takes none in its WHERE"};
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));
    }

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
}

QSqlBuilder::ExecutionResult Updater::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.executeCompiled(build());
    return {executed.status, executed.error, executed.rowsAffected};
}
