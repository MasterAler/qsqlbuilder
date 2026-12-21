#pragma once

#include "CompiledQuery.h"
#include "DialectTraits.h"
#include "SqlReferences.h"

namespace QSqlBuilderInternal {

class SqlFragment
{
public:
    // The caller supplies parameter-free syntax. Only value() emits bind markers.
    static SqlFragment trustedSyntax(QString sql);
    static SqlFragment value(const QVariant& value);
    static SqlFragment invalid(QString message);

    SqlFragment& append(SqlFragment fragment);
    // compile(traits) also refuses what the dialect cannot carry in one statement.
    QSqlBuilder::CompilationResult compile() const;
    QSqlBuilder::CompilationResult compile(const DialectTraits& traits) const;

private:
    QString m_sql;
    QVariantList m_bindings;
    QString m_error;
};

QStringList parseSimpleName(const QString& name);

// Renders references exactly as supplied: the database resolves bare names.
struct ReferenceRenderer
{
    static SqlFragment identifier(const QStringList& parts, IdentifierQuotes quotes);
    static SqlFragment table(const QSqlBuilder::TableRef& table, IdentifierQuotes quotes);
    static SqlFragment expression(const QSqlBuilder::ColumnRef& column, IdentifierQuotes quotes);
    static SqlFragment expression(const QSqlBuilder::RawSql& raw);
    static SqlFragment expression(const QVariant& value);
    static SqlFragment projection(const QSqlBuilder::Projection& projection, const QStringList& sourceQualifier,
                                  IdentifierQuotes quotes);
    static QString outputName(const QSqlBuilder::Projection& projection);
    static QStringList qualifier(const QSqlBuilder::TableRef& table);
};

}
