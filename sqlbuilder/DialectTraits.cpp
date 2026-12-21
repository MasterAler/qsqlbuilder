#include "DialectTraits.h"

#include <stdexcept>

namespace QSqlBuilderInternal {

DialectTraits DialectTraits::standalone(QSqlBuilder::Dialect dialect)
{
    using QSqlBuilder::Dialect;
    switch (dialect)
    {
    case Dialect::PostgreSQL:
        return {IdentifierQuotes::DoubleQuotes, Pagination::LimitOffset, InsertResultSyntax::Returning,
                IdentifierQuotes::DoubleQuotes, true};
    case Dialect::SQLite:
        // SQLite can interpret an unknown double-quoted RETURNING name as a string.
        return {IdentifierQuotes::DoubleQuotes, Pagination::LimitRequiredForOffset, InsertResultSyntax::Returning,
                IdentifierQuotes::Backticks, true};
    case Dialect::SqlServer:
        return {IdentifierQuotes::Brackets, Pagination::Unsupported, InsertResultSyntax::Unsupported,
                IdentifierQuotes::Brackets, true};
    }
    throw std::invalid_argument("QSqlBuilder: invalid SQL dialect");
}

}
