#include "Where.h"
#include "SqlFragment.h"

#include <type_traits>
#include <utility>

namespace OP
{

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

// The two inclusive bounds of a BETWEEN, bound in caller order.
struct Bounds
{
    QVariant low;
    QVariant high;
};

struct Clause::Node
{
    struct Predicate
    {
        // What the predicate is about: a column, or an aggregate over one, for having()
        std::variant<ColumnRef, Aggregate> subject;
        QString op;
        std::variant<ColumnRef, QVariant, QVariantList, Bounds, RawSql, std::monostate> operand;

        SqlFragment render(IdentifierQuotes quotes) const
        {
            // A predicate renders its references as supplied, so an aggregate takes no qualifier
            auto sql = std::visit([&](const auto& what) {
                using Subject = std::decay_t<decltype(what)>;
                if constexpr (std::is_same_v<Subject, ColumnRef>)
                    return ReferenceRenderer::expression(what, quotes);
                else
                    return ReferenceRenderer::aggregate(what, {}, quotes, quotes);
            }, subject);
            sql.append(SqlFragment::trustedSyntax(op));
            std::visit([&](const auto& rhs) {
                using Operand = std::decay_t<decltype(rhs)>;
                if constexpr (std::is_same_v<Operand, QVariantList>)
                {
                    for (auto value = rhs.cbegin(); value != rhs.cend(); ++value)
                    {
                        if (value != rhs.cbegin())
                            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
                        sql.append(SqlFragment::value(*value));
                    }
                    sql.append(SqlFragment::trustedSyntax(QStringLiteral(")")));
                }
                else if constexpr (std::is_same_v<Operand, Bounds>)
                    sql.append(SqlFragment::value(rhs.low))
                        .append(SqlFragment::trustedSyntax(QStringLiteral(" AND ")))
                        .append(SqlFragment::value(rhs.high));
                else if constexpr (std::is_same_v<Operand, ColumnRef>)
                    sql.append(ReferenceRenderer::expression(rhs, quotes));
                else if constexpr (!std::is_same_v<Operand, std::monostate>)
                    sql.append(ReferenceRenderer::expression(rhs));
            }, operand);
            return sql;
        }
    };

    struct Group
    {
        Kind kind;
        std::shared_ptr<const Node> left;
        std::shared_ptr<const Node> right;
    };

    std::variant<Predicate, RawSql, Group> expression;

    SqlFragment render(IdentifierQuotes quotes) const
    {
        if (const auto* predicate = std::get_if<Predicate>(&expression))
            return predicate->render(quotes);
        if (const auto* raw = std::get_if<RawSql>(&expression))
            return ReferenceRenderer::expression(*raw);

        const auto& group = std::get<Group>(expression);
        if (group.kind == Kind::Not)
            return SqlFragment::trustedSyntax(QStringLiteral("NOT ("))
                .append(group.left->render(quotes))
                .append(SqlFragment::trustedSyntax(QStringLiteral(")")));

        return SqlFragment::trustedSyntax(QStringLiteral("("))
            .append(group.left->render(quotes))
            .append(SqlFragment::trustedSyntax(group.kind == Kind::And ? QStringLiteral(") AND (")
                                                                      : QStringLiteral(") OR (")))
            .append(group.right->render(quotes))
            .append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    }

    bool hasAggregate() const
    {
        if (const auto* predicate = std::get_if<Predicate>(&expression))
            return std::holds_alternative<QSqlBuilder::Aggregate>(predicate->subject);
        if (const auto* group = std::get_if<Group>(&expression))
            return group->left->hasAggregate() || (group->right && group->right->hasAggregate());
        return false;    // trusted SQL is not parsed
    }
};

struct PredicateBuilder
{
    static Clause predicate(Clause::Node::Predicate predicate)
    {
        return Clause(std::make_shared<Clause::Node>(Clause::Node{std::move(predicate)}));
    }

    // A plain name, or a dotted path of identifiers: each component is quoted on its own
    static ColumnRef column(const QString& name)
    {
        return ColumnRef::qualified(name.split(QLatin1Char('.')));
    }
};

Clause::Clause(std::shared_ptr<const Node> node)
    : m_node(std::move(node))
{ }

namespace
{

// What an empty clause, one moved from, reports wherever it is built: on its own, or as the
// predicate of a statement, which then fails to compile instead of running unrestricted
QString emptyClauseProblem()
{
    return QStringLiteral("OP::Clause is empty: it was moved from with std::move and used again. "
                          "Pass it without std::move to reuse it, or build the predicate again");
}

}

Clause Clause::empty()
{
    return Clause(std::shared_ptr<const Node>());
}

Clause Clause::trustedSql(const QString& sql)
{
    return Clause(std::make_shared<Node>(Node{RawSql(sql)}));
}

Clause Clause::operator!() const
{
    if (!m_node)
        return empty();
    return Clause(std::make_shared<Node>(Node{Node::Group{Kind::Not, m_node, {}}}));
}

Clause Clause::combine(Kind kind, const Clause& other) const
{
    // An empty operand empties the whole clause: keeping the other side alone would run
    // half a predicate, and nothing says which half was lost
    if (!m_node || !other.m_node)
        return empty();
    return Clause(std::make_shared<Node>(Node{Node::Group{kind, m_node, other.m_node}}));
}

Clause Clause::operator&&(const Clause& other) const
{
    return combine(Kind::And, other);
}

Clause Clause::operator||(const Clause& other) const
{
    return combine(Kind::Or, other);
}

SqlFragment Clause::render(IdentifierQuotes quotes) const
{
    if (!m_node)
        return SqlFragment::invalid(emptyClauseProblem());
    return m_node->render(quotes);
}

bool Clause::hasAggregate() const
{
    return m_node && m_node->hasAggregate();
}

CompilationResult Clause::build() const
{
    return render(IdentifierQuotes::DoubleQuotes).compile();
}

Clause EQ(const QString& fieldName, const QVariant& value)
{
    return EQ(PredicateBuilder::column(fieldName), value);
}

Clause EQ(const ColumnRef& column, const QVariant& value)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" = "), value});
}

Clause NEQ(const QString& fieldName, const QVariant& value)
{
    return NEQ(PredicateBuilder::column(fieldName), value);
}

Clause NEQ(const ColumnRef& column, const QVariant& value)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" != "), value});
}

Clause LT(const QString& fieldName, const QVariant& value)
{
    return LT(PredicateBuilder::column(fieldName), value);
}

Clause LT(const ColumnRef& column, const QVariant& value)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" < "), value});
}

Clause GT(const QString& fieldName, const QVariant& value)
{
    return GT(PredicateBuilder::column(fieldName), value);
}

Clause GT(const ColumnRef& column, const QVariant& value)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" > "), value});
}

Clause LE(const QString& fieldName, const QVariant& value)
{
    return LE(PredicateBuilder::column(fieldName), value);
}

Clause LE(const ColumnRef& column, const QVariant& value)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" <= "), value});
}

Clause GE(const QString& fieldName, const QVariant& value)
{
    return GE(PredicateBuilder::column(fieldName), value);
}

Clause GE(const ColumnRef& column, const QVariant& value)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" >= "), value});
}

Clause IN(const QString& fieldName, const QVariantList& values)
{
    return IN(PredicateBuilder::column(fieldName), values);
}

Clause IN(const ColumnRef& column, const QVariantList& values)
{
    if (values.isEmpty())
        return Clause::trustedSql(QStringLiteral("1 = 0"));
    return PredicateBuilder::predicate({column, QStringLiteral(" IN ("), values});
}

Clause NOT_IN(const QString& fieldName, const QVariantList& values)
{
    return !IN(fieldName, values);
}

Clause NOT_IN(const ColumnRef& column, const QVariantList& values)
{
    return !IN(column, values);
}

Clause IS_NULL(const QString& fieldName)
{
    return IS_NULL(PredicateBuilder::column(fieldName));
}

Clause IS_NULL(const ColumnRef& column)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" IS NULL"), std::monostate{}});
}

Clause IS_NOT_NULL(const QString& fieldName)
{
    return !IS_NULL(fieldName);
}

Clause IS_NOT_NULL(const ColumnRef& column)
{
    return !IS_NULL(column);
}

Clause LIKE(const QString& fieldName, const QVariant& pattern)
{
    return LIKE(PredicateBuilder::column(fieldName), pattern);
}

Clause LIKE(const ColumnRef& column, const QVariant& pattern)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" LIKE "), pattern});
}

Clause BETWEEN(const QString& fieldName, const QVariant& low, const QVariant& high)
{
    return BETWEEN(PredicateBuilder::column(fieldName), low, high);
}

Clause BETWEEN(const ColumnRef& column, const QVariant& low, const QVariant& high)
{
    return PredicateBuilder::predicate({column, QStringLiteral(" BETWEEN "), Bounds{low, high}});
}

}

namespace QSqlBuilder {

OP::Clause operator==(const ColumnRef& left, const ColumnRef& right)
{
    return OP::PredicateBuilder::predicate({left, QStringLiteral(" = "), right});
}

OP::Clause operator==(const ColumnRef& left, const QVariant& right)
{
    return OP::EQ(left, right);
}

OP::Clause operator!=(const ColumnRef& left, const ColumnRef& right)
{
    return OP::PredicateBuilder::predicate({left, QStringLiteral(" != "), right});
}

OP::Clause operator!=(const ColumnRef& left, const QVariant& right)
{
    return OP::NEQ(left, right);
}

OP::Clause operator==(const Aggregate& aggregate, const QVariant& value)
{
    return OP::PredicateBuilder::predicate({aggregate, QStringLiteral(" = "), value});
}

OP::Clause operator!=(const Aggregate& aggregate, const QVariant& value)
{
    return OP::PredicateBuilder::predicate({aggregate, QStringLiteral(" != "), value});
}

OP::Clause operator<(const Aggregate& aggregate, const QVariant& value)
{
    return OP::PredicateBuilder::predicate({aggregate, QStringLiteral(" < "), value});
}

OP::Clause operator<=(const Aggregate& aggregate, const QVariant& value)
{
    return OP::PredicateBuilder::predicate({aggregate, QStringLiteral(" <= "), value});
}

OP::Clause operator>(const Aggregate& aggregate, const QVariant& value)
{
    return OP::PredicateBuilder::predicate({aggregate, QStringLiteral(" > "), value});
}

OP::Clause operator>=(const Aggregate& aggregate, const QVariant& value)
{
    return OP::PredicateBuilder::predicate({aggregate, QStringLiteral(" >= "), value});
}

}
