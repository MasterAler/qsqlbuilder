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
                Pagination::LimitOffset, InsertResultSyntax::Returning, true, 0, 0};
    case Dialect::SQLite:
        // SQLite can interpret unknown double-quoted names as strings in expressions.
        return {IdentifierQuotes::DoubleQuotes, IdentifierQuotes::Backticks,
                Pagination::LimitRequiredForOffset, InsertResultSyntax::Returning, true, 0, 0};
    case Dialect::SqlServer:
        // SQL Server 2012 or later: OFFSET/FETCH after ORDER BY, OUTPUT INSERTED
        // before VALUES. 2093 is the library's conservative budget for one
        // prepared statement, measured through QODBC on the tested drivers
        // against the server's 2100 parameters, part of which the driver's own
        // call uses; 1000 rows is what the server takes in a VALUES list.
        return {IdentifierQuotes::Brackets, IdentifierQuotes::Brackets,
                Pagination::OffsetFetch, InsertResultSyntax::OutputInserted, true, 2093, 1000};
    }
    throw std::invalid_argument("QSqlBuilder: invalid SQL dialect");
}

}
