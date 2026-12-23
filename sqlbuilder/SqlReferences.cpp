#include <QSqlBuilder/SqlReferences.h>
#include "SqlFragment.h"

#include <utility>

namespace QSqlBuilder {

ColumnRef::ColumnRef(QString name) : m_parts{std::move(name)} {}
ColumnRef::ColumnRef(QStringList parts, bool aliased) : m_parts(std::move(parts)), m_aliased(aliased) {}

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
    QStringList parts = QSqlBuilder::detail::ReferenceRenderer::qualifier(*this);
    if (!parts.isEmpty())
        parts.append(std::move(column));
    return ColumnRef(std::move(parts), m_alias.has_value());
}

RawSql::RawSql(QString sql) : m_sql(std::move(sql)) {}

Projection RawSql::as(QString alias) const
{
    Projection projection(*this);
    projection.m_alias = std::move(alias);
    return projection;
}

Aggregate::Aggregate(Function function, std::optional<ColumnRef> column)
    : m_function(function), m_column(std::move(column))
{ }

Projection Aggregate::as(QString alias) const
{
    Projection projection(*this);
    projection.m_alias = std::move(alias);
    return projection;
}

Aggregate COUNT()
{
    return Aggregate(Aggregate::Function::Count, std::nullopt);
}

Aggregate COUNT(const ColumnRef& column)
{
    return Aggregate(Aggregate::Function::Count, column);
}

Aggregate COUNT_DISTINCT(const ColumnRef& column)
{
    return Aggregate(Aggregate::Function::CountDistinct, column);
}

Aggregate SUM(const ColumnRef& column)
{
    return Aggregate(Aggregate::Function::Sum, column);
}

Aggregate AVG(const ColumnRef& column)
{
    return Aggregate(Aggregate::Function::Avg, column);
}

// Parenthesized as the declarations: a MIN(a, b) or MAX(a, b) macro of the consumer does not
// expand here, and the names stay the functions'.
Aggregate (MIN)(const ColumnRef& column)
{
    return Aggregate(Aggregate::Function::Min, column);
}

Aggregate (MAX)(const ColumnRef& column)
{
    return Aggregate(Aggregate::Function::Max, column);
}

Projection::Projection(ColumnRef column) : m_expression(std::move(column)) {}
Projection::Projection(RawSql expression) : m_expression(std::move(expression)) {}
Projection::Projection(Aggregate expression) : m_expression(std::move(expression)) {}

}

namespace QSqlBuilder::detail {

using namespace QSqlBuilder;


SqlFragment ReferenceRenderer::identifier(const QStringList& parts, IdentifierQuotes quotes)
{
    if (parts.isEmpty())
        return SqlFragment::invalid(QStringLiteral("Expected an identifier; use structured names or explicit RawSql for expressions"));

    const QChar opening = quotes == IdentifierQuotes::Brackets ? QLatin1Char('[')
        : quotes == IdentifierQuotes::Backticks ? QLatin1Char('`') : QLatin1Char('"');
    const QChar closing = quotes == IdentifierQuotes::Brackets ? QLatin1Char(']') : opening;
    QStringList quoted;
    for (QString part : parts)
    {
        if (part.trimmed().isEmpty() || part.contains(QChar::Null))
            return SqlFragment::invalid(QStringLiteral("An identifier component must be nonempty and contain no NUL"));
        part.replace(closing, QString(2, closing));
        quoted.append(opening + part + closing);
    }
    return SqlFragment::trustedSyntax(quoted.join(QLatin1Char('.')));
}

QStringList ReferenceRenderer::qualifier(const TableRef& table)
{
    return table.m_alias ? QStringList{*table.m_alias} : table.m_parts;
}

SqlFragment ReferenceRenderer::table(const TableRef& table, IdentifierQuotes quotes)
{
    auto sql = identifier(table.m_parts, quotes);
    if (table.m_alias)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" AS "))).append(identifier({*table.m_alias}, quotes));
    return sql;
}

SqlFragment ReferenceRenderer::expression(const ColumnRef& column, IdentifierQuotes quotes)
{
    return identifier(column.m_parts, quotes);
}

SqlFragment ReferenceRenderer::expression(const RawSql& raw)
{
    if (raw.m_sql.trimmed().isEmpty() || raw.m_sql.contains(QChar::Null))
        return SqlFragment::invalid(QStringLiteral("RawSql must be nonempty and contain no NUL"));
    return SqlFragment::trustedSyntax(raw.m_sql);
}

SqlFragment ReferenceRenderer::expression(const QVariant& value)
{
    return SqlFragment::value(value);
}

// A column as SELECT uses it, in a projection, in GROUP BY and ORDER BY: a bare name
// qualified with the table or its alias when nothing is joined. Next to a JOIN nothing
// qualifies it, and it is quoted the strict way, where the dialect has a stricter quote
// than quotes: SQLite reads a double-quoted name that resolves to nothing as a string
// literal, and a misspelled column would group, sort or count by a constant.
SqlFragment ReferenceRenderer::column(const ColumnRef& column, const QStringList& sourceQualifier,
                                      IdentifierQuotes quotes, IdentifierQuotes strictQuotes)
{
    if (column.m_parts.size() != 1)
        return expression(column, quotes);
    if (!sourceQualifier.isEmpty())
        return identifier(sourceQualifier + column.m_parts, quotes);
    return identifier(column.m_parts, strictQuotes);
}

// The function and its column, or COUNT(*): the column renders as a reference does where the
// aggregate stands, qualified in a projection or an ORDER BY term, as it is in a predicate.
SqlFragment ReferenceRenderer::aggregate(const Aggregate& aggregate, const QStringList& sourceQualifier,
                                         IdentifierQuotes quotes, IdentifierQuotes strictQuotes)
{
    using Function = Aggregate::Function;
    const Function function = aggregate.m_function;
    const char* const name = function == Function::Count || function == Function::CountDistinct ? "COUNT"
                            : function == Function::Sum ? "SUM"
                            : function == Function::Avg ? "AVG"
                            : function == Function::Min ? "MIN"
                                                        : "MAX";
    auto sql = SqlFragment::trustedSyntax(QLatin1String(name) + QLatin1Char('('));
    if (function == Function::CountDistinct)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral("DISTINCT ")));
    if (aggregate.m_column)
        sql.append(column(*aggregate.m_column, sourceQualifier, quotes, strictQuotes));
    else
        sql.append(SqlFragment::trustedSyntax(QStringLiteral("*")));
    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(")")));
}

SqlFragment ReferenceRenderer::projection(const Projection& projection, const QStringList& sourceQualifier,
                                          IdentifierQuotes quotes, IdentifierQuotes strictQuotes)
{
    SqlFragment sql;
    if (const auto* column = std::get_if<ColumnRef>(&projection.m_expression))
        sql = ReferenceRenderer::column(*column, sourceQualifier, quotes, strictQuotes);
    else if (const auto* aggregate = std::get_if<Aggregate>(&projection.m_expression))
        sql = ReferenceRenderer::aggregate(*aggregate, sourceQualifier, quotes, strictQuotes);
    else
        sql = expression(std::get<RawSql>(projection.m_expression));

    if (projection.m_alias)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" AS "))).append(identifier({*projection.m_alias}, quotes));
    return sql;
}

QString ReferenceRenderer::outputName(const Projection& projection)
{
    if (projection.m_alias)
        return *projection.m_alias;
    if (const auto* column = std::get_if<ColumnRef>(&projection.m_expression))
        return unqualifiedName(*column);
    return {};
}

QString ReferenceRenderer::aliasedTargetProblem(const TableRef& target, const QString& statement)
{
    if (!target.m_alias)
        return QString();
    return QStringLiteral("%1 cannot target an aliased table; a write names the table without as()")
        .arg(statement);
}

QString ReferenceRenderer::foreignColumnProblem(const TableRef& target, const ColumnRef& column,
                                                const QString& statement)
{
    const auto foreign = [&] {
        return QStringLiteral("%1 names a column of another table reference: %2")
            .arg(statement, column.m_parts.join(QLatin1Char('.')));
    };

    // From an aliased table: its qualifier is the alias, which a target never has,
    // whatever the alias spells
    if (column.m_aliased)
        return foreign();

    // Compared component by component: QStringList::operator== trips STL4043 on
    // Qt 5.15 with the current MSVC STL
    const QStringList parts = column.m_parts;
    const int qualifiers = parts.size() - 1;
    if (qualifiers < 1)
        return QString();

    const QStringList targetParts = qualifier(target);
    bool same = targetParts.size() == qualifiers;
    for (int i = 0; same && i < qualifiers; ++i)
        same = parts.at(i) == targetParts.at(i);

    return same ? QString() : foreign();
}

QString ReferenceRenderer::unqualifiedName(const ColumnRef& column)
{
    return column.m_parts.isEmpty() ? QString() : column.m_parts.last();
}

}
