#include "DialectTraits.h"

#include <QChar>

#include <stdexcept>

namespace QSqlBuilder::detail {

DialectTraits DialectTraits::standalone(QSqlBuilder::Dialect dialect)
{
    using QSqlBuilder::Dialect;
    switch (dialect)
    {
    case Dialect::PostgreSQL:
        return {IdentifierQuotes::DoubleQuotes, IdentifierQuotes::DoubleQuotes,
                IdentifierCase::Sensitive, Pagination::LimitOffset, InsertResultSyntax::Returning,
                true, 0, 0};
    case Dialect::SQLite:
        // SQLite can interpret unknown double-quoted names as strings in expressions,
        // and tells identifiers apart by ASCII case alone: name and NAME are one column.
        return {IdentifierQuotes::DoubleQuotes, IdentifierQuotes::Backticks,
                IdentifierCase::AsciiInsensitive, Pagination::LimitRequiredForOffset,
                InsertResultSyntax::Returning, true, 0, 0};
    case Dialect::SqlServer:
        // SQL Server 2012 or later: OFFSET/FETCH after ORDER BY, OUTPUT INSERTED
        // before VALUES. 2093 is the library's conservative budget for one
        // prepared statement, measured through QODBC on the tested drivers
        // against the server's 2100 parameters, part of which the driver's own
        // call uses; 1000 rows is what the server takes in a VALUES list.
        // Whether names differ by case is the column collation's: not guessed here.
        return {IdentifierQuotes::Brackets, IdentifierQuotes::Brackets,
                IdentifierCase::Sensitive, Pagination::OffsetFetch,
                InsertResultSyntax::OutputInserted, true, 2093, 1000};
    }
    throw std::invalid_argument("QSqlBuilder: invalid SQL dialect");
}

bool sameIdentifier(const QString& one, const QString& another, IdentifierCase identifierCase)
{
    if (identifierCase == IdentifierCase::Sensitive)
        return one == another;
    if (one.size() != another.size())
        return false;

    // ASCII letters fold, as in SQLite; any other character is compared as it is
    for (int i = 0; i < one.size(); ++i)
    {
        const QChar a = one.at(i);
        const QChar b = another.at(i);
        if (a == b)
            continue;
        if (a.unicode() >= 0x80 || b.unicode() >= 0x80 || a.toLower() != b.toLower())
            return false;
    }
    return true;
}

}
