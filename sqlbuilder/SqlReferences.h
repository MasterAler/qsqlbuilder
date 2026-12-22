#pragma once

#include <QStringList>
#include <QVariant>

#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

namespace QSqlBuilderInternal { struct ReferenceRenderer; }

namespace QSqlBuilder {

class Projection;

class ColumnRef
{
public:
    explicit ColumnRef(QString name);
    static ColumnRef qualified(QStringList parts);
    Projection as(QString alias) const;

private:
    friend class TableRef;
    // aliased: made by an aliased table, so that the qualifier is its alias
    explicit ColumnRef(QStringList parts, bool aliased = false);
    friend struct QSqlBuilderInternal::ReferenceRenderer;
    QStringList m_parts;
    // A write target is never aliased, so a reference that is comes from elsewhere,
    // whatever the alias spells
    bool m_aliased = false;
};

class TableRef
{
public:
    explicit TableRef(QString name);
    static TableRef qualified(QStringList parts);
    TableRef as(QString alias) const;
    ColumnRef operator[](QString column) const;

private:
    explicit TableRef(QStringList parts);
    friend struct QSqlBuilderInternal::ReferenceRenderer;
    QStringList m_parts;
    std::optional<QString> m_alias;
};

// A SQL NULL whose type comes from the typed column it is assigned to. It takes
// a type from a Column<T> only (Column.h); whether the column may be NULL at all
// is for the database to say.
struct SqlNull final {};
inline constexpr SqlNull sqlNull{};

class RawSql
{
public:
    // Caller-supplied SQL syntax. The prepared builder owns all bind markers.
    explicit RawSql(QString sql);
    Projection as(QString alias) const;

private:
    friend struct QSqlBuilderInternal::ReferenceRenderer;
    QString m_sql;
};

class Projection
{
public:
    Projection(ColumnRef column);
    Projection(RawSql expression);

private:
    friend class ColumnRef;
    friend class RawSql;
    friend struct QSqlBuilderInternal::ReferenceRenderer;
    std::variant<ColumnRef, RawSql> m_expression;
    std::optional<QString> m_alias;
};

}

namespace QSqlBuilderInternal {

// False for every T, and dependent on them, so that a static_assert waits for instantiation.
template <typename... Ts>
struct AlwaysFalse : std::false_type {};

// What set() refuses a column and a value with: the call does not compile. The
// type is there so that a declaration can tell the refusal from a match.
struct Rejected {};

// One SET assignment of the structured UPDATE, in call order.
struct Assignment
{
    QSqlBuilder::ColumnRef column;
    QVariant value;
};

// How set() takes the value of a column reference: a plain ColumnRef binds any
// QVariant, as the dynamic form does, and takes no sqlNull, having no type to
// give it. Column.h specializes this for Column<T>, with the typed rules.
template <typename Column, typename = void>
struct AssignmentBinding
{
    static constexpr bool typed = false;

    template <typename Value>
    static constexpr bool accepts()
    {
        return std::is_base_of_v<QSqlBuilder::ColumnRef, Column>
            && std::is_convertible_v<const Value&, QVariant>;
    }

    template <typename Value>
    static QVariant bind(Value&& value)
    {
        return std::forward<Value>(value);
    }
};

}
