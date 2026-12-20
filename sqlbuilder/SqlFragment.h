#pragma once

#include "CompiledQuery.h"
#include "SqlReferences.h"

#include <QMap>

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

using LegacyQualifiers = QMap<QString, QStringList>;

QStringList parseSimpleName(const QString& name);

struct ReferenceRenderer
{
    static SqlFragment table(const QSqlBuilder::TableRef& table);
    static SqlFragment expression(const QSqlBuilder::ColumnRef& column, const LegacyQualifiers& qualifiers = {});
    static SqlFragment expression(const QSqlBuilder::RawSql& raw, const LegacyQualifiers& = {});
    static SqlFragment expression(const QVariant& value, const LegacyQualifiers& = {});
    static SqlFragment projection(const QSqlBuilder::Projection& projection, const LegacyQualifiers& qualifiers,
                                  const QStringList& sourceQualifier);
    static QString outputName(const QSqlBuilder::Projection& projection);
    static QString unqualifiedColumn(const QSqlBuilder::Projection& projection);
    static QStringList qualifier(const QSqlBuilder::TableRef& table);
};

}
