#pragma once

#include <QSqlBuilder/Dialect.h>

#include <QString>

namespace QSqlBuilder::detail {

enum class IdentifierQuotes { DoubleQuotes, Brackets, Backticks };
enum class Pagination { LimitOffset, LimitRequiredForOffset, OffsetFetch };
enum class InsertResultSyntax { Unsupported, Returning, OutputInserted };

// How an engine tells two identifier names apart.
enum class IdentifierCase
{
    Sensitive,          // by their exact text
    AsciiInsensitive    // SQLite: by their ASCII letters whatever the case, and by nothing else
};

struct DialectTraits
{
    IdentifierQuotes quotes;
    IdentifierQuotes strictQuotes;
    IdentifierCase identifierCase;
    Pagination pagination;
    InsertResultSyntax insertResult;
    bool rightJoin;
    // What one prepared statement may bind and one VALUES list may hold on the
    // engine, or zero where the dialect sets no such limit here.
    int maxParameters;
    int maxInsertRows;

    static DialectTraits standalone(QSqlBuilder::Dialect dialect);
};

// Whether two names are one identifier on the dialect.
bool sameIdentifier(const QString& one, const QString& another, IdentifierCase identifierCase);

}
