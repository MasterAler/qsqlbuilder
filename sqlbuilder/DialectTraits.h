#pragma once

#include "Dialect.h"

namespace QSqlBuilderInternal {

enum class IdentifierQuotes { DoubleQuotes, Brackets, Backticks };
enum class Pagination { LimitOffset, LimitRequiredForOffset, OffsetFetch };
enum class InsertResultSyntax { Unsupported, Returning, OutputInserted };

struct DialectTraits
{
    IdentifierQuotes quotes;
    IdentifierQuotes strictQuotes;
    Pagination pagination;
    InsertResultSyntax insertResult;
    bool rightJoin;
    // What one prepared statement may bind and one VALUES list may hold on the
    // engine, or zero where the dialect sets no such limit here.
    int maxParameters;
    int maxInsertRows;

    static DialectTraits standalone(QSqlBuilder::Dialect dialect);
};

}
