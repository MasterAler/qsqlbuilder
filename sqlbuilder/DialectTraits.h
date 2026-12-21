#pragma once

#include "Dialect.h"

namespace QSqlBuilderInternal {

enum class IdentifierQuotes { DoubleQuotes, Brackets, Backticks };
enum class Pagination { LimitOffset, LimitRequiredForOffset, Unsupported };
enum class InsertResultSyntax { Unsupported, Returning, OutputInserted };

struct DialectTraits
{
    IdentifierQuotes quotes;
    Pagination pagination;
    InsertResultSyntax insertResult;
    IdentifierQuotes insertResultQuotes;
    bool rightJoin;

    static DialectTraits standalone(QSqlBuilder::Dialect dialect);
};

}
