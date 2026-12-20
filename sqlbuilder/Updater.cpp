#include "Updater.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <optional>
#include <utility>

using QSqlBuilderInternal::quoteColumn;
using QSqlBuilderInternal::SqlFragment;

struct Updater::UpdaterPrivate
{
    QString table;
    QVariantMap values;
    std::optional<OP::Clause> where;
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

QSqlBuilder::CompilationResult Updater::build() const
{
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires a target table")};
    if (impl->values.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires at least one SET value")};

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("UPDATE %1 SET ").arg(impl->table));
    for (auto value = impl->values.cbegin(); value != impl->values.cend(); ++value)
    {
        if (value != impl->values.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
        sql.append(SqlFragment::trustedSyntax(quoteColumn(value.key()) + QStringLiteral(" = ")));
        sql.append(SqlFragment::value(value.value()));
    }

    if (impl->where)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render());

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile();
}

bool Updater::perform() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    return context.performCompiled(build()).rowsAffected > 0;
}
