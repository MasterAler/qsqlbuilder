#include "Selector.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <QSet>

#include <optional>
#include <utility>

using QSqlBuilderInternal::quoteColumn;
using QSqlBuilderInternal::SqlFragment;

struct Selector::SelectorPrivate
{
    struct JoinPart
    {
        QString table;
        std::pair<QString, QString> columns;
        Join::JoinType type;
        bool preferJoinedTable;
    };

    SelectorPrivate(const QString& table, const QStringList& fields)
        : table(table), fields(fields)
    { }

    QString table;
    QStringList fields;
    std::optional<OP::Clause> where;
    QString order;
    QString having;
    QString groupBy;
    int limit = 0;
    std::optional<int> offset;
    QList<JoinPart> joins;

    QString qualifiedColumn(const QString& table, const QString& column) const
    {
        return quoteColumn(table) + QLatin1Char('.') + quoteColumn(column);
    }

    QMap<QString, QString> resolveLegacyColumns(const QueryContext& context,
                                                const QStringList& baseColumns, const QStringList& projection) const
    {
        const QSet<QString> base(baseColumns.cbegin(), baseColumns.cend());
        QMap<QString, QString> qualifiers;
        for (const auto& join : joins)
        {
            const auto joinedColumns = context.tableColumnNames(join.table);
            const QSet<QString> joined(joinedColumns.cbegin(), joinedColumns.cend());
            for (const QString& name : projection)
            {
                if (base.contains(name) && joined.contains(name) && !qualifiers.contains(name))
                    qualifiers.insert(name, join.preferJoinedTable ? join.table : table);
            }
        }
        return qualifiers;
    }
};

Selector::Selector(const Query* q, const QStringList& fields)
    : m_context(Query::contextOf(q)), impl(new SelectorPrivate(q->m_tableName, fields))
{ }

Selector::Selector(const QString& table, const QStringList& fields)
    : impl(new SelectorPrivate(table, fields))
{ }

Selector::~Selector() = default;
Selector::Selector(Selector&&) = default;
Selector& Selector::operator=(Selector&&) = default;

Selector Selector::join(const QString& otherTable, const std::pair<QString, QString>& joinColumns,
                        Join::JoinType joinType, bool resolveDisambigToOther)
{
    impl->joins.append(SelectorPrivate::JoinPart{otherTable, joinColumns, joinType, resolveDisambigToOther});
    return std::move(*this);
}

Selector Selector::where(OP::Clause&& clause) &&
{
    impl->where = std::move(clause);
    return std::move(*this);
}

Selector Selector::limit(int count) &&
{
    impl->limit = count;
    return std::move(*this);
}

Selector Selector::orderBy(const QString& field, Order::OrderType selectOrder) &&
{
    impl->order = QStringLiteral(" ORDER BY %1 %2").arg(field, QVariant::fromValue(selectOrder).toString());
    return std::move(*this);
}

Selector Selector::groupBy(const QString& field) &&
{
    impl->groupBy = QStringLiteral(" GROUP BY %1").arg(field);
    return std::move(*this);
}

Selector Selector::having(const QString& havingClause) &&
{
    impl->having = QStringLiteral(" HAVING %1").arg(havingClause);
    return std::move(*this);
}

Selector Selector::offset(int offset) &&
{
    impl->offset = offset;
    return std::move(*this);
}

QSqlBuilder::CompilationResult Selector::build() const
{
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("SELECT requires a target table")};

    QStringList fields = impl->fields;
    QMap<QString, QString> qualifiers;
    if (m_context && (fields.isEmpty() || !impl->joins.isEmpty()))
    {
        const auto error = m_context->connectionError();
        if (error.isValid())
            return QSqlBuilder::CompileError{error.databaseText()};

        const auto baseColumns = m_context->tableColumnNames(impl->table);
        if (fields.isEmpty())
            fields = baseColumns;

        qualifiers = impl->resolveLegacyColumns(*m_context, baseColumns, fields);
    }

    if (fields.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("SELECT requires an explicit or discoverable projection")};

    return compile(fields, qualifiers);
}

QSqlBuilder::CompilationResult Selector::compile(const QStringList& fields,
                                                const QMap<QString, QString>& qualifiers) const
{
    const bool discoveredFields = impl->fields.isEmpty();
    QStringList projection;
    for (const QString& field : fields)
    {
        const auto qualifier = qualifiers.constFind(field);
        if (qualifier != qualifiers.cend())
            projection.append(impl->qualifiedColumn(*qualifier, field));
        else
            projection.append(discoveredFields ? quoteColumn(field) : field);
    }

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("SELECT %1 FROM %2")
                                              .arg(projection.join(QStringLiteral(", ")), impl->table));

    for (const auto& join : impl->joins)
    {
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" %1 JOIN %2 ON %3 = %4")
            .arg(QVariant::fromValue(join.type).toString(), join.table,
                 impl->qualifiedColumn(impl->table, join.columns.first),
                 impl->qualifiedColumn(join.table, join.columns.second))));
    }

    if (impl->where)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(qualifiers));

    sql.append(SqlFragment::trustedSyntax(impl->groupBy + impl->having + impl->order));
    if (impl->limit > 0)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" LIMIT "))).append(SqlFragment::value(impl->limit));
    if (impl->offset)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" OFFSET "))).append(SqlFragment::value(*impl->offset));

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile();
}

QVariantList Selector::perform() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    if ((impl->fields.isEmpty() || !impl->joins.isEmpty()) && !context.checkConnection())
        return {};

    const auto executed = context.performCompiled(build());
    QVariantList result;
    result.reserve(executed.rows.size());
    for (const auto& row : executed.rows)
    {
        QVariantMap fields;
        for (int i = 0; i < executed.columns.size(); ++i)
            fields[executed.columns.at(i)] = row.at(i);
        result.append(fields);
    }
    return result;
}
