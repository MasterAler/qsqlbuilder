#include "Updater.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <optional>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Updater::UpdaterPrivate
{
    QString table;
    QVariantMap values;
    std::optional<OP::Clause> where;
    bool allRows = false;
};

Updater::Updater(const Query* q, const QVariantMap& updateValues)
    : m_context(Query::contextOf(q))
    , impl(new UpdaterPrivate{q->m_tableName, updateValues, {}})
{ }

Updater::Updater(const QString& table, const QVariantMap& updateValues)
    : impl(new UpdaterPrivate{table, updateValues, {}})
{ }

Updater::~Updater() = default;
Updater::Updater(Updater&&) = default;
Updater& Updater::operator=(Updater&&) = default;

Updater Updater::where(OP::Clause&& clause) &&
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
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires a target table")};
    if (impl->values.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires at least one SET value")};
    if (!impl->where && !impl->allRows)
        return QSqlBuilder::CompileError{QStringLiteral("UPDATE without where() targets every row; allRows() allows that")};

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("UPDATE %1 SET ").arg(impl->table));
    for (auto value = impl->values.cbegin(); value != impl->values.cend(); ++value)
    {
        if (value != impl->values.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
        sql.append(ReferenceRenderer::identifier({value.key()}, traits.quotes));
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" = ")));
        sql.append(SqlFragment::value(value.value()));
    }

    if (impl->where)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
}

bool Updater::perform() &&
{
    return std::move(*this).execute().rowsAffected > 0;
}

QSqlBuilder::ExecutionResult Updater::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.performCompiled(build());
    return {executed.status, executed.error, executed.rowsAffected};
}
