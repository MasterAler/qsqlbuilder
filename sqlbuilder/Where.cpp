#include "Where.h"
#include "SqlFragment.h"

#include <utility>

namespace OP
{

using QSqlBuilderInternal::quoteColumn;
using QSqlBuilderInternal::SqlFragment;

struct Clause::Node
{
    Kind kind;
    QString column;
    SqlFragment suffix;
    std::shared_ptr<const Node> left;
    std::shared_ptr<const Node> right;

    SqlFragment render(const QMap<QString, QString>& qualifiers) const
    {
        switch (kind)
        {
        case Kind::Column:
        {
            QString prefix;
            const auto qualifier = qualifiers.constFind(column);
            if (qualifier != qualifiers.cend())
                prefix = quoteColumn(*qualifier) + QLatin1Char('.');
            return SqlFragment::trustedSyntax(prefix + quoteColumn(column)).append(suffix);
        }
        case Kind::Syntax:
            return suffix;
        case Kind::Not:
            return SqlFragment::trustedSyntax(QStringLiteral("NOT ("))
                .append(left->render(qualifiers))
                .append(SqlFragment::trustedSyntax(QStringLiteral(")")));
        case Kind::And:
        case Kind::Or:
            return SqlFragment::trustedSyntax(QStringLiteral("("))
                .append(left->render(qualifiers))
                .append(SqlFragment::trustedSyntax(kind == Kind::And ? QStringLiteral(") AND (")
                                                                   : QStringLiteral(") OR (")))
                .append(right->render(qualifiers))
                .append(SqlFragment::trustedSyntax(QStringLiteral(")")));
        }

        Q_UNREACHABLE();
        return {};
    }
};

struct PredicateBuilder
{
    static Clause column(const QString& field, SqlFragment suffix)
    {
        return Clause(std::make_shared<Clause::Node>(
            Clause::Node{Clause::Kind::Column, field, std::move(suffix), {}, {}}));
    }

    static Clause compare(const QString& field, const QString& op, const QVariant& value)
    {
        return column(field, SqlFragment::trustedSyntax(op).append(SqlFragment::value(value)));
    }
};

Clause::Clause(std::shared_ptr<const Node> node)
    : m_node(std::move(node))
{ }

Clause::Clause(const QString& field, const QString& op, const QString& value)
    : Clause(PredicateBuilder::column(field, SqlFragment::trustedSyntax(
          QStringLiteral(" %1 %2").arg(op, value))))
{ }

Clause Clause::trustedSql(const QString& sql)
{
    return Clause(std::make_shared<Node>(Node{Kind::Syntax, {}, SqlFragment::trustedSyntax(sql), {}, {}}));
}

Clause Clause::operator!() &&
{
    return Clause(std::make_shared<Node>(Node{Kind::Not, {}, {}, m_node, {}}));
}

Clause Clause::combine(Kind kind, const Clause& other) const
{
    return Clause(std::make_shared<Node>(Node{kind, {}, {}, m_node, other.m_node}));
}

Clause Clause::operator&&(Clause&& other) &&
{
    return combine(Kind::And, other);
}

Clause Clause::operator||(Clause&& other) &&
{
    return combine(Kind::Or, other);
}

SqlFragment Clause::render(const QMap<QString, QString>& qualifiers) const
{
    return m_node->render(qualifiers);
}

QSqlBuilder::CompilationResult Clause::build() const
{
    return render().compile();
}

Clause EQ(const QString& fieldName, const QVariant& value)
{
    return PredicateBuilder::compare(fieldName, QStringLiteral(" = "), value);
}

Clause NEQ(const QString& fieldName, const QVariant& value)
{
    return PredicateBuilder::compare(fieldName, QStringLiteral(" != "), value);
}

Clause LT(const QString& fieldName, const QVariant& value)
{
    return PredicateBuilder::compare(fieldName, QStringLiteral(" < "), value);
}

Clause GT(const QString& fieldName, const QVariant& value)
{
    return PredicateBuilder::compare(fieldName, QStringLiteral(" > "), value);
}

Clause LE(const QString& fieldName, const QVariant& value)
{
    return PredicateBuilder::compare(fieldName, QStringLiteral(" <= "), value);
}

Clause GE(const QString& fieldName, const QVariant& value)
{
    return PredicateBuilder::compare(fieldName, QStringLiteral(" >= "), value);
}

Clause IN(const QString& fieldName, const QVariantList& values)
{
    if (values.isEmpty())
        return Clause::trustedSql(QStringLiteral("1 = 0"));

    auto suffix = SqlFragment::trustedSyntax(QStringLiteral(" IN ("));
    for (auto value = values.cbegin(); value != values.cend(); ++value)
    {
        if (value != values.cbegin())
            suffix.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
        suffix.append(SqlFragment::value(*value));
    }
    suffix.append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    return PredicateBuilder::column(fieldName, std::move(suffix));
}

Clause IS_NULL(const QString& fieldName)
{
    return PredicateBuilder::column(fieldName, SqlFragment::trustedSyntax(QStringLiteral(" IS NULL")));
}

}
