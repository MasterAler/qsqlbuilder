#include "SqlFragment.h"

#include <utility>

namespace QSqlBuilderInternal {

SqlFragment SqlFragment::trustedSyntax(QString sql)
{
    SqlFragment fragment;
    fragment.m_sql = std::move(sql);
    return fragment;
}

SqlFragment SqlFragment::value(const QVariant& value)
{
    SqlFragment fragment;
    fragment.m_sql = QStringLiteral("?");
    fragment.m_bindings.append(value);
    return fragment;
}

SqlFragment& SqlFragment::append(SqlFragment fragment)
{
    m_sql += fragment.m_sql;
    m_bindings += fragment.m_bindings;
    return *this;
}

CompilationResult SqlFragment::compile() const
{
    if (m_sql.trimmed().isEmpty())
        return CompileError{QStringLiteral("SQL statement is empty")};

    return CompiledQuery(m_sql, m_bindings);
}

}
