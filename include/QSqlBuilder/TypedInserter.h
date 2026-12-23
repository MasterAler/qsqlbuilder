#pragma once

#include <initializer_list>
#include <memory>
#include <utility>

#include "Column.h"
#include "Inserter.h"
#include "detail/TypedValues.h"

namespace QSqlBuilder {

class Query;

// An INSERT with at least one row of values: more values(), then returning(), build() and
// execute(). It wraps the non-template RowInserter, which keeps the rows, the
// connection and the statement.
template <typename... Types>
class TypedRowInserter : public detail::TypedValues<TypedRowInserter<Types...>, Types...>
{
public:
    Q_DISABLE_COPY(TypedRowInserter)
    TypedRowInserter(TypedRowInserter&&) noexcept = default;
    TypedRowInserter& operator=(TypedRowInserter&&) noexcept = default;

    // Checked at build like the fields
    TypedRowInserter returning(std::initializer_list<ColumnRef> columns) &&
    {
        return TypedRowInserter(std::move(m_rows).returning(columns));
    }

    QSqlBuilder::CompilationResult build() const { return m_rows.build(); }
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const { return m_rows.build(dialect); }
    QSqlBuilder::InsertResult execute() && { return std::move(m_rows).execute(); }

private:
    friend class TypedInserter<Types...>;
    friend struct detail::TypedValues<TypedRowInserter<Types...>, Types...>;
    explicit TypedRowInserter(RowInserter rows) : m_rows(std::move(rows)) {}
    // Another row joins the statement's own list: nothing is rebuilt
    TypedRowInserter acceptRow(QVariantList row) &&
    {
        m_rows = std::move(m_rows).values(row);
        return std::move(*this);
    }

    RowInserter m_rows;
};

// An INSERT into the declared columns, before any values(): values() is all it takes, so
// nothing can be built or executed until a row is in. It wraps the non-template Inserter.
template <typename... Types>
class TypedInserter : public detail::TypedValues<TypedInserter<Types...>, Types...>
{
    static_assert(sizeof...(Types) > 0, "an INSERT names at least one column");

public:
    Q_DISABLE_COPY(TypedInserter)
    // Offline: values(), then build(), PostgreSQL by default
    TypedInserter(const TableRef& table, const Column<Types>&... columns)
        : m_inserter(nullptr, table, detail::references(columns...)) {}
    TypedInserter(TypedInserter&&) noexcept = default;
    TypedInserter& operator=(TypedInserter&&) noexcept = default;

private:
    friend class Query;
    friend struct detail::TypedValues<TypedInserter, Types...>;
    TypedInserter(std::shared_ptr<detail::QueryContext> context, TableRef table, QList<ColumnRef> fields)
        : m_inserter(std::move(context), std::move(table), std::move(fields)) {}
    TypedRowInserter<Types...> acceptRow(QVariantList row) &&
    {
        return TypedRowInserter<Types...>(std::move(m_inserter).values(row));
    }

    Inserter m_inserter;
};

}
