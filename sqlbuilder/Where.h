#pragma once

#include <memory>
#include <QMap>

#include "CompiledQuery.h"

class Deleter;
class Selector;
class Updater;

namespace QSqlBuilderInternal { class SqlFragment; }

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

    Clause operator!() &&;
    Clause operator&&(Clause&& other) &&;
    Clause operator||(Clause&& other) &&;
    QSqlBuilder::CompilationResult build() const;

private:
    struct Node;
    enum class Kind { Column, Syntax, Not, And, Or };

    explicit Clause(std::shared_ptr<const Node> node);
    Clause combine(Kind kind, const Clause& other) const;
    QSqlBuilderInternal::SqlFragment render(const QMap<QString, QString>& qualifiers = {}) const;

    friend struct PredicateBuilder;
    friend class ::Deleter;
    friend class ::Selector;
    friend class ::Updater;

    std::shared_ptr<const Node> m_node;
};

Clause EQ(const QString& fieldName, const QVariant& value);
Clause NEQ(const QString& fieldName, const QVariant& value);
Clause LT(const QString& fieldName, const QVariant& value);
Clause GT(const QString& fieldName, const QVariant& value);
Clause LE(const QString& fieldName, const QVariant& value);
Clause GE(const QString& fieldName, const QVariant& value);
Clause IN(const QString& fieldName, const QVariantList& values);
Clause IS_NULL(const QString& fieldName);

}
