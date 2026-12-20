#pragma once

#include "CompiledQuery.h"

namespace QSqlBuilderInternal {

QString quoteColumn(QString name);

class SqlFragment
{
public:
    // The caller supplies parameter-free syntax. Only value() emits bind markers.
    static SqlFragment trustedSyntax(QString sql);
    static SqlFragment value(const QVariant& value);

    SqlFragment& append(SqlFragment fragment);
    QSqlBuilder::CompilationResult compile() const;

private:
    QString m_sql;
    QVariantList m_bindings;
};

}
