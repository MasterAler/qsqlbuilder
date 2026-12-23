#include "SqlFragment.h"

#include <utility>

namespace QSqlBuilder::detail {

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

SqlFragment SqlFragment::invalid(QString message)
{
    SqlFragment fragment;
    fragment.m_error = std::move(message);
    return fragment;
}

SqlFragment& SqlFragment::append(SqlFragment fragment)
{
    if (m_error.isEmpty())
        m_error = std::move(fragment.m_error);
    m_sql += fragment.m_sql;
    m_bindings += fragment.m_bindings;
    return *this;
}

QSqlBuilder::CompilationResult SqlFragment::compile() const
{
    if (!m_error.isEmpty())
        return QSqlBuilder::CompileError{m_error};
    if (m_sql.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("SQL statement is empty")};

    return QSqlBuilder::CompiledQuery(m_sql, m_bindings);
}

QSqlBuilder::CompilationResult SqlFragment::compile(const DialectTraits& traits) const
{
    QSqlBuilder::CompilationResult result = compile();
    if (const auto* statement = std::get_if<QSqlBuilder::CompiledQuery>(&result))
    {
        const int count = statement->bindings().size();
        if (traits.maxParameters && count > traits.maxParameters)
            return QSqlBuilder::CompileError{QStringLiteral(
                "The statement binds %1 values, and this database takes at most %2 in one statement; "
                "split it into several statements").arg(count).arg(traits.maxParameters)};
    }
    return result;
}

}
