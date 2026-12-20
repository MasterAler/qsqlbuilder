#include "SqlReferences.h"
#include "SqlFragment.h"

#include <utility>

namespace QSqlBuilder {

ColumnRef::ColumnRef(QString name) : m_parts{std::move(name)} {}
ColumnRef::ColumnRef(QStringList parts) : m_parts(std::move(parts)) {}

ColumnRef ColumnRef::qualified(QStringList parts)
{
    return ColumnRef(std::move(parts));
}

Projection ColumnRef::as(QString alias) const
{
    Projection projection(*this);
    projection.m_alias = std::move(alias);
    return projection;
}

TableRef::TableRef(QString name) : m_parts{std::move(name)} {}
TableRef::TableRef(QStringList parts) : m_parts(std::move(parts)) {}

TableRef TableRef::qualified(QStringList parts)
{
    return TableRef(std::move(parts));
}

TableRef TableRef::as(QString alias) const
{
    TableRef table(*this);
    table.m_alias = std::move(alias);
    return table;
}

ColumnRef TableRef::operator[](QString column) const
{
    QStringList parts = QSqlBuilderInternal::ReferenceRenderer::qualifier(*this);
    if (!parts.isEmpty())
        parts.append(std::move(column));
    return ColumnRef::qualified(std::move(parts));
}

RawSql::RawSql(QString sql) : m_sql(std::move(sql)) {}

Projection RawSql::as(QString alias) const
{
    Projection projection(*this);
    projection.m_alias = std::move(alias);
    return projection;
}

Projection::Projection(ColumnRef column) : m_expression(std::move(column)) {}
Projection::Projection(RawSql expression) : m_expression(std::move(expression)) {}

}

namespace QSqlBuilderInternal {

using namespace QSqlBuilder;

QStringList parseSimpleName(const QString& name)
{
    const auto parts = name.split(QLatin1Char('.'));
    for (const QString& part : parts)
    {
        if (part.isEmpty() || (!part.front().isLetter() && part.front() != QLatin1Char('_')))
            return {};
        for (const QChar ch : part)
            if (!ch.isLetterOrNumber() && ch != QLatin1Char('_'))
                return {};
    }
    return parts;
}

static SqlFragment identifier(const QStringList& parts)
{
    if (parts.isEmpty())
        return SqlFragment::invalid(QStringLiteral("Expected an identifier; use structured names or explicit RawSql for expressions"));

    QStringList quoted;
    for (const QString& part : parts)
    {
        if (part.trimmed().isEmpty() || part.contains(QChar::Null))
            return SqlFragment::invalid(QStringLiteral("An identifier component must be nonempty and contain no NUL"));
        quoted.append(quoteColumn(part));
    }
    return SqlFragment::trustedSyntax(quoted.join(QLatin1Char('.')));
}

QStringList ReferenceRenderer::qualifier(const TableRef& table)
{
    return table.m_alias ? QStringList{*table.m_alias} : table.m_parts;
}

SqlFragment ReferenceRenderer::table(const TableRef& table)
{
    auto sql = identifier(table.m_parts);
    if (table.m_alias)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" AS "))).append(identifier({*table.m_alias}));
    return sql;
}

SqlFragment ReferenceRenderer::expression(const ColumnRef& column, const LegacyQualifiers& qualifiers)
{
    if (column.m_parts.size() == 1)
    {
        const auto qualifier = qualifiers.constFind(column.m_parts.first());
        if (qualifier != qualifiers.cend())
            return identifier(*qualifier + column.m_parts);
    }
    return identifier(column.m_parts);
}

SqlFragment ReferenceRenderer::expression(const RawSql& raw, const LegacyQualifiers&)
{
    if (raw.m_sql.trimmed().isEmpty() || raw.m_sql.contains(QChar::Null))
        return SqlFragment::invalid(QStringLiteral("RawSql must be nonempty and contain no NUL"));
    return SqlFragment::trustedSyntax(raw.m_sql);
}

SqlFragment ReferenceRenderer::expression(const QVariant& value, const LegacyQualifiers&)
{
    return SqlFragment::value(value);
}

SqlFragment ReferenceRenderer::projection(const Projection& projection, const LegacyQualifiers& qualifiers,
                                         const QStringList& sourceQualifier)
{
    SqlFragment sql;
    if (const auto* column = std::get_if<ColumnRef>(&projection.m_expression))
    {
        if (column->m_parts.size() == 1 && !sourceQualifier.isEmpty())
            sql = identifier(sourceQualifier + column->m_parts);
        else
            sql = expression(*column, qualifiers);
    }
    else
        sql = expression(std::get<RawSql>(projection.m_expression));

    if (projection.m_alias)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" AS "))).append(identifier({*projection.m_alias}));
    return sql;
}

QString ReferenceRenderer::outputName(const Projection& projection)
{
    if (projection.m_alias)
        return *projection.m_alias;
    if (const auto* column = std::get_if<ColumnRef>(&projection.m_expression))
        return column->m_parts.isEmpty() ? QString() : column->m_parts.last();
    return {};
}

QString ReferenceRenderer::unqualifiedColumn(const Projection& projection)
{
    if (const auto* column = std::get_if<ColumnRef>(&projection.m_expression))
        if (column->m_parts.size() == 1)
            return column->m_parts.first();
    return {};
}

}
