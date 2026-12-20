#pragma once

#include <QStringList>

#include <optional>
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
    explicit ColumnRef(QStringList parts);
    friend struct QSqlBuilderInternal::ReferenceRenderer;
    QStringList m_parts;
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
