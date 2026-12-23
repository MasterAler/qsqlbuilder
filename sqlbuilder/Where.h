#pragma once

#include <memory>

#include "CompiledQuery.h"
#include "Dialect.h"
#include "SqlReferences.h"

class Deleter;
class Selector;
class Updater;

namespace QSqlBuilderInternal { class SqlFragment; enum class IdentifierQuotes; }

namespace OP
{

class Clause
{
public:
    Clause(const Clause&) = default;
    Clause& operator=(const Clause&) = default;
    // A real move: the source is left empty, holding no predicate. An empty clause may be
    // destroyed, assigned to and copied; a clause combined of it is empty too, and building
    // it, alone or as the predicate of a statement, says so: nothing runs without its predicate.
    Clause(Clause&&) noexcept = default;
    Clause& operator=(Clause&&) noexcept = default;

    // Caller-supplied SQL predicate, without bind markers.
    static Clause trustedSql(const QString& sql);

    Clause operator!() const;
    Clause operator&&(const Clause& other) const;
    Clause operator||(const Clause& other) const;
    QSqlBuilder::CompilationResult build() const;

private:
    struct Node;
    enum class Kind { Not, And, Or };

    explicit Clause(std::shared_ptr<const Node> node);
    static Clause empty();
    Clause combine(Kind kind, const Clause& other) const;
    QSqlBuilderInternal::SqlFragment render(QSqlBuilderInternal::IdentifierQuotes quotes) const;
    // Whether a structured aggregate predicate is anywhere in the clause, under its grouping;
    // trusted SQL is not parsed. The builders ask, to keep aggregates in having() alone.
    bool hasAggregate() const;

    friend struct PredicateBuilder;
    friend class ::Deleter;
    friend class ::Selector;
    friend class ::Updater;

    std::shared_ptr<const Node> m_node;
};

Clause EQ(const QString& fieldName, const QVariant& value);
Clause EQ(const QSqlBuilder::ColumnRef& column, const QVariant& value);
Clause NEQ(const QString& fieldName, const QVariant& value);
Clause NEQ(const QSqlBuilder::ColumnRef& column, const QVariant& value);
Clause LT(const QString& fieldName, const QVariant& value);
Clause LT(const QSqlBuilder::ColumnRef& column, const QVariant& value);
Clause GT(const QString& fieldName, const QVariant& value);
Clause GT(const QSqlBuilder::ColumnRef& column, const QVariant& value);
Clause LE(const QString& fieldName, const QVariant& value);
Clause LE(const QSqlBuilder::ColumnRef& column, const QVariant& value);
Clause GE(const QString& fieldName, const QVariant& value);
Clause GE(const QSqlBuilder::ColumnRef& column, const QVariant& value);
Clause IN(const QString& fieldName, const QVariantList& values);
Clause IN(const QSqlBuilder::ColumnRef& column, const QVariantList& values);
Clause NOT_IN(const QString& fieldName, const QVariantList& values);
Clause NOT_IN(const QSqlBuilder::ColumnRef& column, const QVariantList& values);
Clause IS_NULL(const QString& fieldName);
Clause IS_NULL(const QSqlBuilder::ColumnRef& column);
// NOT IN and IS NOT NULL are IN and IS_NULL under !: NOT (...), and an empty NOT IN is true
// for every row.
Clause IS_NOT_NULL(const QString& fieldName);
Clause IS_NOT_NULL(const QSqlBuilder::ColumnRef& column);
// The pattern is bound as given; wildcards, escaping and case sensitivity are the caller's
// and the database's.
Clause LIKE(const QString& fieldName, const QVariant& pattern);
Clause LIKE(const QSqlBuilder::ColumnRef& column, const QVariant& pattern);
// Both bounds inclusive, bound in caller order.
Clause BETWEEN(const QString& fieldName, const QVariant& low, const QVariant& high);
Clause BETWEEN(const QSqlBuilder::ColumnRef& column, const QVariant& low, const QVariant& high);

}

namespace QSqlBuilder {

OP::Clause operator==(const ColumnRef& left, const ColumnRef& right);
OP::Clause operator==(const ColumnRef& left, const QVariant& right);
OP::Clause operator!=(const ColumnRef& left, const ColumnRef& right);
OP::Clause operator!=(const ColumnRef& left, const QVariant& right);

// An aggregate against a bound value, for having(). A WHERE predicate, an ON predicate, an
// UPDATE and a DELETE refuse such a clause at build time, wherever it stands in the grouping.
OP::Clause operator==(const Aggregate& aggregate, const QVariant& value);
OP::Clause operator!=(const Aggregate& aggregate, const QVariant& value);
OP::Clause operator<(const Aggregate& aggregate, const QVariant& value);
OP::Clause operator<=(const Aggregate& aggregate, const QVariant& value);
OP::Clause operator>(const Aggregate& aggregate, const QVariant& value);
OP::Clause operator>=(const Aggregate& aggregate, const QVariant& value);

}
