#include "Selector.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <QSet>

#include <optional>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Selector::SelectorPrivate
{
    struct JoinPart
    {
        TableRef table;
        QString legacyName;
        std::pair<QString, QString> columns;
        Join::JoinType type;
        bool preferJoinedTable;
    };

    TableRef table;
    QList<Projection> fields;
    QString legacyName;
    std::optional<OP::Clause> where;
    QString order;
    QString having;
    QString groupBy;
    int limit = 0;
    std::optional<int> offset;
    QList<JoinPart> joins;

    static std::unique_ptr<SelectorPrivate> fromLegacy(const QString& table, const QStringList& fields)
    {
        QList<Projection> projection;
        for (const QString& field : fields)
        {
            if (field == QLatin1String("*"))
                projection.append(RawSql(field));
            else
                projection.append(ColumnRef::qualified(parseSimpleName(field)));
        }

        auto parts = parseSimpleName(table);
        const QString legacyName = parts.isEmpty() ? QString() : table;
        return std::unique_ptr<SelectorPrivate>(
            new SelectorPrivate{TableRef::qualified(std::move(parts)), std::move(projection), legacyName});
    }

    bool needsMetadata() const
    {
        return !legacyName.isEmpty() && (fields.isEmpty() || !joins.isEmpty());
    }

    LegacyQualifiers resolveLegacyColumns(const QueryContext& context,
                                          const QStringList& baseColumns, const QList<Projection>& projection) const
    {
        const QSet<QString> base(baseColumns.cbegin(), baseColumns.cend());
        LegacyQualifiers qualifiers;
        for (const auto& join : joins)
        {
            if (join.legacyName.isEmpty())
                continue;
            const auto joinedColumns = context.tableColumnNames(join.legacyName);
            const QSet<QString> joined(joinedColumns.cbegin(), joinedColumns.cend());
            for (const auto& field : projection)
            {
                const QString name = ReferenceRenderer::unqualifiedColumn(field);
                if (base.contains(name) && joined.contains(name) && !qualifiers.contains(name))
                    qualifiers.insert(name, ReferenceRenderer::qualifier(join.preferJoinedTable ? join.table : table));
            }
        }
        return qualifiers;
    }
};

Selector::Selector(const Query* q, const QStringList& fields)
    : m_context(Query::contextOf(q)), impl(SelectorPrivate::fromLegacy(q->m_tableName, fields))
{ }

Selector::Selector(const QString& table, const QStringList& fields)
    : impl(SelectorPrivate::fromLegacy(table, fields))
{ }

Selector::Selector(TableRef table, QList<Projection> fields)
    : impl(new SelectorPrivate{std::move(table), std::move(fields)})
{ }

Selector::Selector(const Query* q, TableRef table, QList<Projection> fields)
    : Selector(std::move(table), std::move(fields))
{
    m_context = Query::contextOf(q);
}

Selector::~Selector() = default;
Selector::Selector(Selector&&) = default;
Selector& Selector::operator=(Selector&&) = default;

Selector Selector::join(const QString& otherTable, const std::pair<QString, QString>& joinColumns,
                        Join::JoinType joinType, bool resolveDisambigToOther)
{
    auto parts = parseSimpleName(otherTable);
    const QString legacyName = parts.isEmpty() ? QString() : otherTable;
    impl->joins.append(SelectorPrivate::JoinPart{TableRef::qualified(std::move(parts)),
                                                 legacyName, joinColumns, joinType, resolveDisambigToOther});
    return std::move(*this);
}

Selector Selector::where(OP::Clause clause) &&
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
    auto fields = impl->fields;
    LegacyQualifiers qualifiers;
    if (m_context && impl->needsMetadata())
    {
        const auto error = m_context->connectionError();
        if (error.isValid())
            return QSqlBuilder::CompileError{error.databaseText()};

        const auto baseColumns = m_context->tableColumnNames(impl->legacyName);
        if (fields.isEmpty())
            for (const QString& name : baseColumns)
                fields.append(ColumnRef(name));

        qualifiers = impl->resolveLegacyColumns(*m_context, baseColumns, fields);
    }

    if (fields.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("SELECT requires an explicit or discoverable projection")};

    return compile(fields, qualifiers);
}

QSqlBuilder::CompilationResult Selector::compile(const QList<Projection>& fields,
                                                const LegacyQualifiers& qualifiers) const
{
    auto sql = SqlFragment::trustedSyntax(QStringLiteral("SELECT "));
    // SQLite can interpret an unresolved bare quoted name as a string literal.
    const auto sourceQualifier = impl->joins.isEmpty() ? ReferenceRenderer::qualifier(impl->table) : QStringList{};
    QSet<QString> outputNames;
    for (auto field = fields.cbegin(); field != fields.cend(); ++field)
    {
        const QString name = ReferenceRenderer::outputName(*field);
        if (!name.isEmpty())
        {
            if (outputNames.contains(name))
                return CompileError{QStringLiteral("Duplicate SELECT result name: %1; use distinct projection aliases").arg(name)};
            outputNames.insert(name);
        }
        if (field != fields.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
        sql.append(ReferenceRenderer::projection(*field, qualifiers, sourceQualifier));
    }
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(" FROM "))).append(ReferenceRenderer::table(impl->table));

    for (const auto& join : impl->joins)
    {
        const auto on = impl->table[join.columns.first] == join.table[join.columns.second];
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" %1 JOIN ").arg(QVariant::fromValue(join.type).toString())))
            .append(ReferenceRenderer::table(join.table))
            .append(SqlFragment::trustedSyntax(QStringLiteral(" ON ")))
            .append(on.render());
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
    if (impl->needsMetadata() && !context.checkConnection())
        return {};

    const auto executed = context.performCompiled(build(), QueryContext::ResultColumns::UniqueNames);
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
