#pragma once

#include "CompiledQuery.h"
#include "SqlReferences.h"

namespace QSqlBuilderInternal {

QString quoteColumn(QString name);

class SqlFragment
{
public:
    // The caller supplies parameter-free syntax. Only value() emits bind markers.
    static SqlFragment trustedSyntax(QString sql);
    static SqlFragment value(const QVariant& value);
    static SqlFragment invalid(QString message);

    SqlFragment& append(SqlFragment fragment);
    QSqlBuilder::CompilationResult compile() const;

private:
    QString m_sql;
    QVariantList m_bindings;
    QString m_error;
};

QStringList parseSimpleName(const QString& name);

// Renders references exactly as supplied: the database resolves bare names.
struct ReferenceRenderer
{
    static SqlFragment table(const QSqlBuilder::TableRef& table);
    static SqlFragment expression(const QSqlBuilder::ColumnRef& column);
    static SqlFragment expression(const QSqlBuilder::RawSql& raw);
    static SqlFragment expression(const QVariant& value);
    static SqlFragment projection(const QSqlBuilder::Projection& projection, const QStringList& sourceQualifier);
    static QString outputName(const QSqlBuilder::Projection& projection);
    static QStringList qualifier(const QSqlBuilder::TableRef& table);
};

}
