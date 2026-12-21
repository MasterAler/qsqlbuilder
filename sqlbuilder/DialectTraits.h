#pragma once

#include "Dialect.h"

namespace QSqlBuilderInternal {

enum class IdentifierQuotes { DoubleQuotes, Brackets, Backticks };
enum class Pagination { LimitOffset, LimitRequiredForOffset, Unsupported };
enum class InsertResultSyntax { Unsupported, Returning, OutputInserted };

struct DialectTraits
{
    IdentifierQuotes quotes;
    IdentifierQuotes strictQuotes;
    Pagination pagination;
    InsertResultSyntax insertResult;
    bool rightJoin;

    static DialectTraits standalone(QSqlBuilder::Dialect dialect);
};

}
