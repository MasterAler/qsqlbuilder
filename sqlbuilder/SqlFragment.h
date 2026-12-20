#pragma once

#include <QString>
#include <QVariant>

#include <variant>

namespace QSqlBuilderInternal {

class CompiledQuery
{
public:
    const QString& sql() const { return m_sql; }
    const QVariantList& bindings() const { return m_bindings; }

private:
    friend class SqlFragment;
    CompiledQuery(const QString& sql, const QVariantList& bindings)
        : m_sql(sql), m_bindings(bindings)
    { }

    QString m_sql;
    QVariantList m_bindings;
};

struct CompileError
{
    QString message;
};

using CompilationResult = std::variant<CompiledQuery, CompileError>;

class SqlFragment
{
public:
    // The caller supplies parameter-free syntax. Only value() emits bind markers.
    static SqlFragment trustedSyntax(QString sql);
    static SqlFragment value(const QVariant& value);

    SqlFragment& append(SqlFragment fragment);
    CompilationResult compile() const;

private:
    QString m_sql;
    QVariantList m_bindings;
};

}
