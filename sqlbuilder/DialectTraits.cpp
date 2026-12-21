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
        // before VALUES. Measured through QODBC: the server takes 1000 rows in a
        // VALUES list, and the driver's prepared RPC leaves room for 2093 of the
        // statement's own parameters (it reports "maximum of 2100" above that).
        return {IdentifierQuotes::Brackets, IdentifierQuotes::Brackets,
                Pagination::OffsetFetch, InsertResultSyntax::OutputInserted, true, 2093, 1000};
    }
    throw std::invalid_argument("QSqlBuilder: invalid SQL dialect");
}

}
