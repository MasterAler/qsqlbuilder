#pragma once

#include <QStringList>
#include <QVariant>

#include <optional>
#include <variant>

namespace QSqlBuilder {

namespace detail { struct ReferenceRenderer; }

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
    friend struct detail::ReferenceRenderer;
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
    friend struct detail::ReferenceRenderer;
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
    friend struct detail::ReferenceRenderer;
    QString m_sql;
};

// One of a closed set of aggregate functions over a column, or COUNT(*): a value until build
// time, the reference kept for the dialect's quoting and, in a projection or an ORDER BY term,
// the SELECT qualification. The factories below are the way to make one; whether the column
// fits the function, and what comes back, is the database's.
class Aggregate
{
public:
    enum class Function { Count, CountDistinct, Sum, Avg, Min, Max };

    Projection as(QString alias) const;

private:
    // MIN and MAX through their parenthesized names: a consumer with macros of these names,
    // as <sys/param.h> has them on some systems, still includes this header and reaches the
    // two factories as (QSqlBuilder::MIN)(column) and (QSqlBuilder::MAX)(column).
    friend Aggregate COUNT();
    friend Aggregate COUNT(const ColumnRef& column);
    friend Aggregate COUNT_DISTINCT(const ColumnRef& column);
    friend Aggregate SUM(const ColumnRef& column);
    friend Aggregate AVG(const ColumnRef& column);
    friend Aggregate (MIN)(const ColumnRef& column);
    friend Aggregate (MAX)(const ColumnRef& column);
    friend struct detail::ReferenceRenderer;

    Aggregate(Function function, std::optional<ColumnRef> column);

    Function m_function;
    std::optional<ColumnRef> m_column;    // none for COUNT(*)
};

Aggregate COUNT();                                   // COUNT(*), the only one without a column
Aggregate COUNT(const ColumnRef& column);
Aggregate COUNT_DISTINCT(const ColumnRef& column);   // COUNT(DISTINCT column), apart from SELECT DISTINCT
Aggregate SUM(const ColumnRef& column);
Aggregate AVG(const ColumnRef& column);
Aggregate (MIN)(const ColumnRef& column);
Aggregate (MAX)(const ColumnRef& column);

class Projection
{
public:
    Projection(ColumnRef column);
    Projection(RawSql expression);
    Projection(Aggregate expression);

private:
    friend class ColumnRef;
    friend class RawSql;
    friend class Aggregate;
    friend struct detail::ReferenceRenderer;
    std::variant<ColumnRef, RawSql, Aggregate> m_expression;
    std::optional<QString> m_alias;
};

}
