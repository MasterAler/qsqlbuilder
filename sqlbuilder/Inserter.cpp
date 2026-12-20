#include "Inserter.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <utility>

using QSqlBuilderInternal::quoteColumn;
using QSqlBuilderInternal::SqlFragment;

struct Inserter::InserterPrivate
{
    QString table;
    QStringList fields;
    QString returning;
    QList<QVariantList> rows;
};

Inserter::Inserter(const Query* q, const QStringList& fields)
    : m_context(Query::contextOf(q))
    , impl(new InserterPrivate{q->m_tableName, fields, q->m_primaryKey, {}})
{ }

Inserter::Inserter(const QString& table, const QStringList& fields, const QString& returning)
    : impl(new InserterPrivate{table, fields, returning, {}})
{ }

Inserter::~Inserter() = default;
Inserter::Inserter(Inserter&&) = default;
Inserter& Inserter::operator=(Inserter&&) = default;

InserterPerformer Inserter::values(const QVariantList& data) &&
{
    return InserterPerformer(std::move(*this)).values(data);
}

InserterPerformer::InserterPerformer(Inserter&& inserter)
    : m_context(std::move(inserter.m_context))
    , impl(std::move(inserter.impl))
{ }

InserterPerformer::~InserterPerformer() = default;
InserterPerformer::InserterPerformer(InserterPerformer&&) = default;
InserterPerformer& InserterPerformer::operator=(InserterPerformer&&) = default;

InserterPerformer InserterPerformer::values(const QVariantList& data) &&
{
    impl->rows.append(data);
    return std::move(*this);
}

QSqlBuilder::CompilationResult InserterPerformer::build() const
{
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("INSERT requires a target table")};
    if (impl->fields.isEmpty() || impl->rows.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("INSERT requires fields and at least one row of values")};

    for (const auto& row : impl->rows)
    {
        if (row.size() != impl->fields.size())
            return QSqlBuilder::CompileError{QStringLiteral("INSERT row size must match the field count")};
    }

    QString returning = impl->returning;
    if (returning.isEmpty() && m_context)
    {
        const auto error = m_context->connectionError();
        if (error.isValid())
            return QSqlBuilder::CompileError{error.databaseText()};

        const QString primaryKey = m_context->primaryKeyName(impl->table);
        if (!primaryKey.isEmpty())
            returning = quoteColumn(primaryKey);
    }

    if (returning.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("INSERT requires a RETURNING expression or a discoverable primary key")};

    return compile(returning);
}

QSqlBuilder::CompilationResult InserterPerformer::compile(const QString& returning) const
{
    auto sql = SqlFragment::trustedSyntax(QStringLiteral("INSERT INTO %1 (%2) VALUES ")
                                              .arg(impl->table, impl->fields.join(QStringLiteral(", "))));
    for (auto row = impl->rows.cbegin(); row != impl->rows.cend(); ++row)
    {
        if (row != impl->rows.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));

        sql.append(SqlFragment::trustedSyntax(QStringLiteral("(")));
        for (auto value = row->cbegin(); value != row->cend(); ++value)
        {
            if (value != row->cbegin())
                sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
            sql.append(SqlFragment::value(*value));
        }
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    }

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(" RETURNING %1;").arg(returning))).compile();
}

QList<int> InserterPerformer::perform() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    if (impl->returning.isEmpty() && !context.checkConnection())
        return {};

    const auto executed = context.performCompiled(build());
    QList<int> ids;
    for (const auto& row : executed.rows)
        ids.append(row.first().toInt());

    return ids;
}
