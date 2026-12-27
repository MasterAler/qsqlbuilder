#include <QSqlBuilder/Selector.h>
#include "QueryContext.h"
#include "SqlFragment.h"

#include <QSet>

#include <algorithm>
#include <optional>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilder::detail;

namespace
{

// The SQL keyword of each enumerator, or null for a value that is none of them: an enumerator
// cast from another number fails to build, it is never spelled into the statement
const char* joinKeyword(Join type)
{
    switch (type)
    {
    case Join::INNER: return "INNER";
    case Join::LEFT:  return "LEFT";
    case Join::RIGHT: return "RIGHT";
    case Join::CROSS: return "CROSS";
    }
    return nullptr;
}

const char* orderKeyword(Order order)
{
    switch (order)
    {
    case Order::ASC:  return "ASC";
    case Order::DESC: return "DESC";
    }
    return nullptr;
}

}

struct Selector::SelectorPrivate
{
    struct JoinPart
    {
        TableRef table;
        Join type;
        std::optional<OP::Clause> on;
    };

    // What GROUP BY and ORDER BY take for a term: a column reference, a trusted expression
    // or an aggregate. A sort keeps its direction; groupBy() has no overload for an aggregate.
    using Term = std::variant<RawSql, ColumnRef, Aggregate>;
    struct SortTerm
    {
        Term term;
        Order order;
    };

    TableRef table;
    QList<Projection> fields;
    std::optional<OP::Clause> where;
    QList<SortTerm> sorts;    // in call order; none until orderBy() is called
    QList<Term> groups;
    bool distinct = false;
    std::optional<OP::Clause> having;
    std::optional<int> limit;
    std::optional<int> offset;
    QList<JoinPart> joins;
    bool selectAll = false;

    // Names as the shorthand takes them: each one identifier
    static std::unique_ptr<SelectorPrivate> fromNames(const QString& table, const QStringList& fields)
    {
        QList<Projection> projection;
        for (const QString& field : fields)
            projection.append(ColumnRef(field));
        return std::unique_ptr<SelectorPrivate>(new SelectorPrivate{TableRef(table), std::move(projection)});
    }
};

Selector::Selector(const QString& table, const QStringList& fields)
    : impl(SelectorPrivate::fromNames(table, fields))
{ }

Selector::Selector(TableRef table, QList<Projection> fields)
    : impl(new SelectorPrivate{std::move(table), std::move(fields)})
{ }

Selector::Selector(std::shared_ptr<QueryContext> context, TableRef table, QList<Projection> fields)
    : m_context(std::move(context))
    , impl(new SelectorPrivate{std::move(table), std::move(fields)})
{ }

Selector::Selector(std::shared_ptr<QueryContext> context, TableRef table)
    : Selector(std::move(context), std::move(table), {})
{
    impl->selectAll = true;
}

Selector::~Selector() = default;
Selector::Selector(Selector&&) noexcept = default;
Selector& Selector::operator=(Selector&&) noexcept = default;

Selector Selector::join(TableRef otherTable, OP::Clause on, Join joinType) &&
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

Selector Selector::orderBy(const QString& name, Order selectOrder) &&
{
    return std::move(*this).orderBy(ColumnRef(name), selectOrder);
}

Selector Selector::orderBy(const RawSql& expression, Order selectOrder) &&
{
    impl->sorts.append({RawSql(expression), selectOrder});
    return std::move(*this);
}

Selector Selector::orderBy(const ColumnRef& column, Order selectOrder) &&
{
    impl->sorts.append({ColumnRef(column), selectOrder});
    return std::move(*this);
}

Selector Selector::orderBy(const Aggregate& aggregate, Order selectOrder) &&
{
    impl->sorts.append({Aggregate(aggregate), selectOrder});
    return std::move(*this);
}

Selector Selector::groupBy(const QString& name) &&
{
    return std::move(*this).groupBy(ColumnRef(name));
}

Selector Selector::groupBy(const RawSql& expression) &&
{
    impl->groups.append(RawSql(expression));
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
    return compile(std::nullopt);
}

QSqlBuilder::CompilationResult Selector::build(Dialect dialect) const
{
    return compile(dialect);
}

QSqlBuilder::CompilationResult Selector::compile(std::optional<Dialect> dialect) const
{
    if (impl->limit && *impl->limit < 0)
        return CompileError{QStringLiteral("SELECT LIMIT must be non-negative")};

    const bool useContext = m_context && !dialect;
    const bool needsVersion = useContext && std::any_of(impl->joins.cbegin(), impl->joins.cend(),
        [](const SelectorPrivate::JoinPart& join) { return join.type == Join::RIGHT; });
    const auto traits = useContext
        ? (needsVersion ? m_context->versionedDialectTraits() : m_context->dialectTraits())
        : DialectTraits::standalone(dialect.value_or(Dialect::PostgreSQL));

    const auto& fields = impl->fields;
    if (fields.isEmpty() && !impl->selectAll)
        return QSqlBuilder::CompileError{QStringLiteral(
            "SELECT requires a projection: name the columns, or every column with selectAll()")};

    const bool offsetFetch = traits.pagination == Pagination::OffsetFetch;
    const bool paginated = impl->limit || impl->offset;
    if (offsetFetch && paginated)
    {
        if (impl->sorts.isEmpty())
            return CompileError{QStringLiteral(
                "SQL Server pagination requires orderBy(): OFFSET/FETCH needs an explicit sort order")};
        if (impl->offset && *impl->offset < 0)
            return CompileError{QStringLiteral("SQL Server takes no negative OFFSET")};
    }

    const bool topZero = offsetFetch && impl->limit == 0;
    auto sql = SqlFragment::trustedSyntax(impl->distinct ? QStringLiteral("SELECT DISTINCT ")
                                                         : QStringLiteral("SELECT "));
    if (topZero)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral("TOP (0) ")));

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
        sql.append(ReferenceRenderer::projection(*field, sourceQualifier, traits.quotes, traits.strictQuotes));
    }
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(" FROM ")))
        .append(ReferenceRenderer::table(impl->table, traits.quotes));

    for (const auto& join : impl->joins)
    {
        const char* const keyword = joinKeyword(join.type);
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
    // is joined, and strictly quoted when nothing qualifies it. GROUP BY takes the first two
    // alone. A blank name or expression is no column and no sort order on any dialect, wherever
    // it stands among the terms: the renderer refuses it before anything reaches the driver.
    using Term = SelectorPrivate::Term;
    const auto term = [&](const Term& part) {
        if (const auto* aggregate = std::get_if<Aggregate>(&part))
            return ReferenceRenderer::aggregate(*aggregate, sourceQualifier, traits.quotes, traits.strictQuotes);
        if (const auto* column = std::get_if<ColumnRef>(&part))
            return ReferenceRenderer::column(*column, sourceQualifier, traits.quotes, traits.strictQuotes);
        return ReferenceRenderer::expression(std::get<RawSql>(part));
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

    if (!impl->groups.isEmpty())
        sql.append(joined(QStringLiteral(" GROUP BY "), impl->groups, term));

    if (impl->having)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" HAVING "))).append(impl->having->render(traits.strictQuotes));

    // A direction that is none of the two is refused here, whichever other term it stands
    // among: it used to render as a blank one
    for (const auto& sort : impl->sorts)
        if (!orderKeyword(sort.order))
            return CompileError{QStringLiteral("Unsupported ORDER BY direction")};

    const auto sortTerm = [&](const SelectorPrivate::SortTerm& sort) {
        return term(sort.term)
            .append(SqlFragment::trustedSyntax(QStringLiteral(" ") + QLatin1String(orderKeyword(sort.order))));
    };
    if (!impl->sorts.isEmpty())
        sql.append(joined(QStringLiteral(" ORDER BY "), impl->sorts, sortTerm));

    if (offsetFetch)
    {
        if (paginated && !topZero)
        {
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" OFFSET ")))
                .append(SqlFragment::value(impl->offset.value_or(0)))
                .append(SqlFragment::trustedSyntax(QStringLiteral(" ROWS")));
            if (impl->limit)
                sql.append(SqlFragment::trustedSyntax(QStringLiteral(" FETCH NEXT ")))
                    .append(SqlFragment::value(*impl->limit))
                    .append(SqlFragment::trustedSyntax(QStringLiteral(" ROWS ONLY")));
        }
    }
    else
    {
        if (impl->limit)
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" LIMIT "))).append(SqlFragment::value(*impl->limit));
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

    const auto executed = context.executeCompiled(build(), QueryContext::ResultColumns::UniqueNames);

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
