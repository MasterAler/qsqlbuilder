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
    [[deprecated("Use OP helpers for data or Clause::trustedSql() for trusted syntax")]]
    Clause(const QString& field, const QString& op, const QString& value);

    Clause(const Clause&) = default;
    Clause& operator=(const Clause&) = default;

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
    Clause combine(Kind kind, const Clause& other) const;
    QSqlBuilderInternal::SqlFragment render(QSqlBuilderInternal::IdentifierQuotes quotes) const;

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
Clause IS_NULL(const QString& fieldName);
Clause IS_NULL(const QSqlBuilder::ColumnRef& column);

}

namespace QSqlBuilder {

OP::Clause operator==(const ColumnRef& left, const ColumnRef& right);
OP::Clause operator==(const ColumnRef& left, const QVariant& right);
OP::Clause operator!=(const ColumnRef& left, const ColumnRef& right);
OP::Clause operator!=(const ColumnRef& left, const QVariant& right);

}
