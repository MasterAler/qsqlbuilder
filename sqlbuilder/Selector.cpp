#include "Selector.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <QMetaEnum>
#include <QSet>

#include <algorithm>
#include <optional>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Selector::SelectorPrivate
{
    struct JoinPart
    {
        TableRef table;
        Join::JoinType type;
        std::optional<OP::Clause> on;
    };

    TableRef table;
    QList<Projection> fields;
    QString legacyName;
    std::optional<OP::Clause> where;
    QString sort;    // the orderBy() input as given: null until orderBy() is called
    QString order;
    std::optional<OP::Clause> having;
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

    // An omitted projection is the only thing a table's metadata supplies.
    bool needsMetadata() const
    {
        return !legacyName.isEmpty() && fields.isEmpty();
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

Selector Selector::join(TableRef otherTable, OP::Clause on, Join::JoinType joinType) &&
{
    impl->joins.append(SelectorPrivate::JoinPart{std::move(otherTable), joinType, std::move(on)});
    return std::move(*this);
}

Selector Selector::crossJoin(TableRef otherTable) &&
{
    impl->joins.append(SelectorPrivate::JoinPart{std::move(otherTable), Join::CROSS, std::nullopt});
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
    impl->sort = field;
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
    return std::move(*this).having(OP::Clause::trustedSql(havingClause));
}

Selector Selector::having(OP::Clause clause) &&
{
    impl->having = std::move(clause);
    return std::move(*this);
}

Selector Selector::offset(int offset) &&
{
    impl->offset = offset;
    return std::move(*this);
}

QSqlBuilder::CompilationResult Selector::build() const
{
    if (!m_context)
        return build(Dialect::PostgreSQL);

    const bool rightJoin = std::any_of(impl->joins.cbegin(), impl->joins.cend(),
        [](const SelectorPrivate::JoinPart& join) { return join.type == Join::RIGHT; });
    return build(rightJoin ? m_context->versionedDialectTraits() : m_context->dialectTraits());
}

QSqlBuilder::CompilationResult Selector::build(Dialect dialect) const
{
    return build(DialectTraits::standalone(dialect));
}

QSqlBuilder::CompilationResult Selector::build(const DialectTraits& traits) const
{
    auto fields = impl->fields;
    if (m_context && impl->needsMetadata())
    {
        const auto error = m_context->connectionError();
        if (error.isValid())
            return QSqlBuilder::CompileError{error.databaseText()};

        // Discovered in the base table, so qualified with it whatever is joined
        const auto baseQualifier = ReferenceRenderer::qualifier(impl->table);
        for (const QString& name : m_context->tableColumnNames(impl->legacyName))
        {
            QStringList parts = baseQualifier;
            parts.append(name);
            fields.append(ColumnRef::qualified(std::move(parts)));
        }
    }

    if (fields.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("SELECT requires an explicit or discoverable projection")};

    return compile(fields, traits);
}

QSqlBuilder::CompilationResult Selector::compile(const QList<Projection>& fields, const DialectTraits& traits) const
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
        sql.append(ReferenceRenderer::projection(*field, sourceQualifier, traits.quotes));
    }
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(" FROM ")))
        .append(ReferenceRenderer::table(impl->table, traits.quotes));

    for (const auto& join : impl->joins)
    {
        const char* keyword = QMetaEnum::fromType<Join::JoinType>().valueToKey(join.type);
        if (!keyword)
            return CompileError{QStringLiteral("Unsupported JOIN type")};
        if (join.type == Join::CROSS && join.on)
            return CompileError{QStringLiteral("CROSS JOIN cannot have an ON predicate; use crossJoin()")};
        if (join.type == Join::RIGHT && !traits.rightJoin)
            return CompileError{QStringLiteral("RIGHT JOIN requires SQLite 3.39 or later")};

        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" %1 JOIN ").arg(QLatin1String(keyword))))
            .append(ReferenceRenderer::table(join.table, traits.quotes));
        if (join.on)
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" ON "))).append(join.on->render(traits.strictQuotes));
    }

    if (impl->where)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));

    sql.append(SqlFragment::trustedSyntax(impl->groupBy));
    if (impl->having)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" HAVING "))).append(impl->having->render(traits.strictQuotes));
    // A blank sort input is no sort order on any dialect, and would pass for
    // one in the pagination guard below.
    if (!impl->sort.isNull() && impl->sort.trimmed().isEmpty())
        return CompileError{QStringLiteral("orderBy() requires a sort expression")};
    sql.append(SqlFragment::trustedSyntax(impl->order));

    if (traits.pagination == Pagination::OffsetFetch)
    {
        // OFFSET/FETCH is valid after ORDER BY only, and rows of a page have
        // no fixed order without it. TOP is not generated.
        if (impl->limit > 0 || impl->offset)
        {
            if (impl->sort.isNull())
                return CompileError{QStringLiteral(
                    "SQL Server pagination requires orderBy(): OFFSET/FETCH needs an explicit sort order")};
            if (impl->offset && *impl->offset < 0)
                return CompileError{QStringLiteral("SQL Server takes no negative OFFSET")};

            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" OFFSET ")))
                .append(SqlFragment::value(impl->offset ? *impl->offset : 0))
                .append(SqlFragment::trustedSyntax(QStringLiteral(" ROWS")));
            if (impl->limit > 0)
                sql.append(SqlFragment::trustedSyntax(QStringLiteral(" FETCH NEXT ")))
                    .append(SqlFragment::value(impl->limit))
                    .append(SqlFragment::trustedSyntax(QStringLiteral(" ROWS ONLY")));
        }
    }
    else
    {
        if (impl->limit > 0)
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" LIMIT "))).append(SqlFragment::value(impl->limit));
        else if (impl->offset && traits.pagination == Pagination::LimitRequiredForOffset)
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" LIMIT -1")));
        if (impl->offset)
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" OFFSET "))).append(SqlFragment::value(*impl->offset));
    }

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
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
