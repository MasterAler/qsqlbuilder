#include "DialectTraits.h"

#include <stdexcept>

namespace QSqlBuilderInternal {

DialectTraits DialectTraits::standalone(QSqlBuilder::Dialect dialect)
{
    using QSqlBuilder::Dialect;
    switch (dialect)
    {
    case Dialect::PostgreSQL:
        return {IdentifierQuotes::DoubleQuotes, IdentifierQuotes::DoubleQuotes,
                Pagination::LimitOffset, InsertResultSyntax::Returning, true};
    case Dialect::SQLite:
        // SQLite can interpret unknown double-quoted names as strings in expressions.
        return {IdentifierQuotes::DoubleQuotes, IdentifierQuotes::Backticks,
                Pagination::LimitRequiredForOffset, InsertResultSyntax::Returning, true};
    case Dialect::SqlServer:
        return {IdentifierQuotes::Brackets, IdentifierQuotes::Brackets,
                Pagination::Unsupported, InsertResultSyntax::Unsupported, true};
    }
    throw std::invalid_argument("QSqlBuilder: invalid SQL dialect");
}

}
