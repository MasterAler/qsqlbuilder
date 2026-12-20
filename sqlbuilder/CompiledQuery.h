#pragma once

#include <QString>
#include <QVariant>

#include <variant>

namespace QSqlBuilderInternal { class SqlFragment; }

namespace QSqlBuilder {

class CompiledQuery
{
public:
    const QString& sql() const { return m_sql; }
    const QVariantList& bindings() const { return m_bindings; }

private:
    friend class QSqlBuilderInternal::SqlFragment;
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

}
