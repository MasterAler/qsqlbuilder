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

    // What GROUP BY and ORDER BY take for a term: a trusted expression, a column reference or
    // an aggregate. A sort keeps its direction; groupBy() has no overload for an aggregate.
    using Term = std::variant<QString, ColumnRef, Aggregate>;
    struct SortTerm
    {
        Term term;
        Order::OrderType order;
    };

    TableRef table;
    QList<Projection> fields;
    QString legacyName;
    std::optional<OP::Clause> where;
    QList<SortTerm> sorts;    // in call order; none until orderBy() is called
    QList<Term> groups;
    bool distinct = false;
    std::optional<OP::Clause> having;
    int limit = 0;
    std::optional<int> offset;
    QList<JoinPart> joins;
    bool selectAll = false;

    // The table-bound form of a connected Query: a trusted SQL target string, and names
    // that are a plain or a dotted identifier path, or * for every column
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

    // Names as the shorthand takes them: each one identifier
    static std::unique_ptr<SelectorPrivate> fromNames(const QString& table, const QStringList& fields)
    {
        QList<Projection> projection;
        for (const QString& field : fields)
            projection.append(ColumnRef(field));
        return std::unique_ptr<SelectorPrivate>(new SelectorPrivate{TableRef(table), std::move(projection)});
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
    : impl(SelectorPrivate::fromNames(table, fields))
{ }

Selector::Selector(TableRef table, QList<Projection> fields)
    : impl(new SelectorPrivate{std::move(table), std::move(fields)})
{ }

Selector::Selector(const Query* q, TableRef table, QList<Projection> fields)
    : Selector(std::move(table), std::move(fields))
{
    m_context = Query::contextOf(q);
}

Selector::Selector(const Query* q, TableRef table)
    : Selector(q, std::move(table), {})
{
    impl->selectAll = true;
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
    impl->sorts.append({QString(field), selectOrder});
    return std::move(*this);
}

Selector Selector::orderBy(const ColumnRef& column, Order::OrderType selectOrder) &&
{
    impl->sorts.append({ColumnRef(column), selectOrder});
    return std::move(*this);
}

Selector Selector::orderBy(const Aggregate& aggregate, Order::OrderType selectOrder) &&
{
    impl->sorts.append({Aggregate(aggregate), selectOrder});
    return std::move(*this);
}

Selector Selector::groupBy(const QString& field) &&
{
    impl->groups.append(QString(field));
    return std::move(*this);
}

Selector Selector::groupBy(const ColumnRef& column) &&
{
    impl->groups.append(ColumnRef(column));
    return std::move(*this);
}

Selector Selector::distinct() &&
{
    impl->distinct = true;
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

    if (fields.isEmpty() && !impl->selectAll)
        return QSqlBuilder::CompileError{QStringLiteral("SELECT requires an explicit or discoverable projection")};

    return compile(fields, traits);
}

QSqlBuilder::CompilationResult Selector::compile(const QList<Projection>& fields, const DialectTraits& traits) const
{
    auto sql = SqlFragment::trustedSyntax(impl->distinct ? QStringLiteral("SELECT DISTINCT ")
                                                         : QStringLiteral("SELECT "));
    if (impl->selectAll)
    {
        // SQLite accepts only one identifier before .*, even for a qualified FROM.
        const auto qualifier = ReferenceRenderer::qualifier(impl->table);
        if (qualifier.isEmpty())
            return CompileError{QStringLiteral("SELECT requires a source table")};
        const QString& name = qualifier.constLast();
        for (const auto& join : impl->joins)
        {
            const auto joinedQualifier = ReferenceRenderer::qualifier(join.table);
            if (!joinedQualifier.isEmpty() && sameIdentifier(name, joinedQualifier.constLast(), traits.identifierCase))
                return CompileError{QStringLiteral(
                    "Ambiguous selectAll() qualifier: %1; use unique table aliases").arg(name)};
        }
        sql.append(ReferenceRenderer::identifier({name}, traits.quotes))
            .append(SqlFragment::trustedSyntax(QStringLiteral(".*")));
    }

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
        {
            // An aggregate is for having(), over groups that exist only after the WHERE
            if (join.on->hasAggregate())
                return CompileError{QStringLiteral(
                    "An aggregate function belongs in having(): a JOIN ON predicate takes none")};
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" ON "))).append(join.on->render(traits.strictQuotes));
        }
    }

    if (impl->where)
    {
        if (impl->where->hasAggregate())
            return CompileError{QStringLiteral("An aggregate function belongs in having(): the WHERE predicate takes none")};
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));
    }

    // A term of GROUP BY or ORDER BY: a trusted expression as it is, a reference or an aggregate
    // as a projection renders it, with the table or its alias when the name is bare and nothing
    // is joined. GROUP BY takes the first two alone. A blank expression is no column and no sort
    // order on any dialect, wherever it stands among the terms, and is refused before anything
    // reaches the driver.
    using Term = SelectorPrivate::Term;
    const auto term = [&](const Term& part) {
        if (const auto* text = std::get_if<QString>(&part))
            return SqlFragment::trustedSyntax(*text);
        if (const auto* aggregate = std::get_if<Aggregate>(&part))
            return ReferenceRenderer::aggregate(*aggregate, sourceQualifier, traits.quotes);
        return ReferenceRenderer::column(std::get<ColumnRef>(part), sourceQualifier, traits.quotes);
    };
    const auto blank = [](const Term& part) {
        const auto* text = std::get_if<QString>(&part);
        return text && text->trimmed().isEmpty();
    };
    const auto joined = [&](const QString& keyword, const auto& parts, const auto& render) {
        auto clause = SqlFragment::trustedSyntax(keyword);
        for (auto part = parts.cbegin(); part != parts.cend(); ++part)
        {
            if (part != parts.cbegin())
                clause.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
            clause.append(render(*part));
        }
        return clause;
    };

    if (std::any_of(impl->groups.cbegin(), impl->groups.cend(), blank))
        return CompileError{QStringLiteral("groupBy() requires a column or expression")};
    if (!impl->groups.isEmpty())
        sql.append(joined(QStringLiteral(" GROUP BY "), impl->groups, term));

    if (impl->having)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" HAVING "))).append(impl->having->render(traits.strictQuotes));

    const auto sortTerm = [&](const SelectorPrivate::SortTerm& sort) {
        return term(sort.term)
            .append(SqlFragment::trustedSyntax(QLatin1Char(' ') + QVariant::fromValue(sort.order).toString()));
    };
    if (std::any_of(impl->sorts.cbegin(), impl->sorts.cend(),
                    [&](const SelectorPrivate::SortTerm& sort) { return blank(sort.term); }))
        return CompileError{QStringLiteral("orderBy() requires a sort expression")};
    if (!impl->sorts.isEmpty())
        sql.append(joined(QStringLiteral(" ORDER BY "), impl->sorts, sortTerm));

    if (traits.pagination == Pagination::OffsetFetch)
    {
        // OFFSET/FETCH is valid after ORDER BY only, and rows of a page have
        // no fixed order without it. TOP is not generated.
        if (impl->limit > 0 || impl->offset)
        {
            if (impl->sorts.isEmpty())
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

QSqlBuilder::SelectResult Selector::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());

    // The implicit projection is read from the connection, so an unusable one is
    // reported as what it is, before the compilation that could not happen
    const auto executed = context.performCompiled(build(), QueryContext::ResultColumns::UniqueNames,
                                                  impl->needsMetadata());

    QSqlBuilder::SelectResult result{executed.status, executed.error, {}};
    result.rows.reserve(executed.rows.size());
    for (const auto& row : executed.rows)
    {
        QVariantMap fields;
        for (int i = 0; i < executed.columns.size(); ++i)
            fields[executed.columns.at(i)] = row.at(i);
        result.rows.append(std::move(fields));
    }
    return result;
}
