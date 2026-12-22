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
    // A column outside a projection, in GROUP BY and ORDER BY: qualified like a bare
    // projection when the SELECT has one source.
    static SqlFragment column(const QSqlBuilder::ColumnRef& column, const QStringList& sourceQualifier,
                              IdentifierQuotes quotes);
    // An aggregate function and its column, the column as column() renders it.
    static SqlFragment aggregate(const QSqlBuilder::Aggregate& aggregate, const QStringList& sourceQualifier,
                                 IdentifierQuotes quotes);
    static SqlFragment projection(const QSqlBuilder::Projection& projection, const QStringList& sourceQualifier,
                                  IdentifierQuotes quotes);
    static QString outputName(const QSqlBuilder::Projection& projection);
    static QStringList qualifier(const QSqlBuilder::TableRef& table);

    // The checks of a structured write (UPDATE, DELETE, INSERT), each a CompileError
    // message or null. No dialect takes an alias in a write target.
    static QString aliasedTargetProblem(const QSqlBuilder::TableRef& target, const QString& statement);
    // A column of an aliased reference belongs to another table, whatever its alias spells
    // (a target is never aliased); a qualified one must carry the target's own path; a bare
    // name is the database's to resolve.
    static QString foreignColumnProblem(const QSqlBuilder::TableRef& target,
                                        const QSqlBuilder::ColumnRef& column, const QString& statement);
    // The last component, the name SET and an INSERT column list render without a qualifier.
    static QString unqualifiedName(const QSqlBuilder::ColumnRef& column);
};

}
