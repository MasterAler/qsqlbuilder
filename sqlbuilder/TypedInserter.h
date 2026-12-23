#pragma once

// The typed INSERT (issue #41). The declared columns of insert(table, columns...) fix the
// types: every values() is checked against them here, at compile time, and bound by the
// rules of the column's comparisons, sqlNull included. The statement itself stays in the
// non-template Inserter: its SQL, dialects, limits and execution are not duplicated, and
// neither state can be built before a row of values is in.

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

#include "Column.h"
#include "Inserter.h"

QT_FORWARD_DECLARE_CLASS(Query)
struct QueryContext;
namespace QSqlBuilder
{
template <typename... Types> class TypedInserter;
template <typename... Types> class TypedInserterPerformer;
}

namespace QSqlBuilderInternal {

// Whether a type is a Column<T>
template <typename T, typename = void>
struct IsTypedColumn : std::false_type {};
template <typename T>
struct IsTypedColumn<T, std::void_t<typename T::value_type>> : std::is_base_of<QSqlBuilder::ColumnRef, T> {};

template <typename... Columns>
inline constexpr bool areTypedColumns = std::conjunction_v<IsTypedColumn<Columns>...>;

// What insert(table, columns...) takes: a table reference and at least one Column<T>
template <typename Table, typename... Columns>
inline constexpr bool typedInsert = sizeof...(Columns) >= 1
    && std::is_convertible_v<Table&&, QSqlBuilder::TableRef> && areTypedColumns<Columns...>;

// The diagnostic overload must leave dynamic INSERT calls to their own overloads
// even when their table or list argument needs an implicit conversion.
template <typename Table, typename... Columns>
inline constexpr bool dynamicInsert = false;
template <typename Table, typename Fields>
inline constexpr bool dynamicInsert<Table, Fields> =
    (std::is_convertible_v<Table&&, QSqlBuilder::TableRef> &&
     std::is_convertible_v<const Fields&, QList<QSqlBuilder::ColumnRef>>) ||
    (std::is_convertible_v<Table&&, QString> && std::is_convertible_v<const Fields&, QStringList>);

template <typename Table, typename... Columns>
inline constexpr bool typedInsertWithoutColumns = sizeof...(Columns) == 0
    && std::is_convertible_v<Table&&, QSqlBuilder::TableRef>;
template <typename Table, typename... Columns>
inline constexpr bool notTypedInsert = !typedInsert<Table, Columns...>
    && !typedInsertWithoutColumns<Table, Columns...>
    && !dynamicInsert<Table, Columns...>
    && !(sizeof...(Columns) == 0 && std::is_convertible_v<Table&&, QStringList>);

// The diagnostics. Each is instantiated only where its refusal is written, so that the
// compiler names Counts<columns, values>, or ValueMismatch<position, column type, value
// type>, in the instantiation context of its message
template <std::size_t Expected, std::size_t Given>
struct Counts
{
    static_assert(Expected == Given,
                  "values() takes one value per column given to insert(), in their order: "
                  "Counts<columns, values> in this message says how many of each");
};
template <std::size_t Index, typename Expected, typename Actual>
struct ValueMismatch
{
    static_assert(AlwaysFalse<Expected, Actual>::value,
                  "values(): a value has another type than its column's, by the rules of the "
                  "column's comparisons: ValueMismatch<position, column type, value type> in "
                  "this message says which");
};

// The columns as references
template <typename... Columns>
QList<QSqlBuilder::ColumnRef> references(const Columns&... columns)
{
    QList<QSqlBuilder::ColumnRef> fields;
    fields.reserve(int(sizeof...(Columns)));
    (fields.append(QSqlBuilder::ColumnRef(columns)), ...);
    return fields;
}

// A pack carried as a type, to pair two packs
template <typename... Types>
struct Pack {};
template <std::size_t I, typename... Types>
using PackAt = std::tuple_element_t<I, std::tuple<Types...>>;

// Whether every value has the type of the column at its position, read pair by pair. A
// trait of types alone: an expression in a template argument is not for every MSVC. One
// side running out of pairs is no match, so a row of another arity reads false, never
// ill-formed.
template <typename Types, typename Values>
struct RowsMatch : std::false_type {};
template <>
struct RowsMatch<Pack<>, Pack<>> : std::true_type {};
template <typename T, typename... Types, typename V, typename... Values>
struct RowsMatch<Pack<T, Types...>, Pack<V, Values...>>
    : std::integral_constant<bool, AssignmentBinding<QSqlBuilder::Column<T>>::template accepts<V>()
                                         && RowsMatch<Pack<Types...>, Pack<Values...>>::value> {};

// The first position where the row does not match, the column count when every one does
template <typename... Types, std::size_t... I, typename... Values>
constexpr std::size_t firstMismatch(std::index_sequence<I...>, Pack<Values...>)
{
    std::size_t bad = sizeof...(Types);
    ((AssignmentBinding<QSqlBuilder::Column<Types>>::template accepts<PackAt<I, Values...>>()
          ? void()
          : void(bad = std::min(bad, I))),
     ...);
    return bad;
}

// The row, each value bound as the type of the column at its position
template <typename... Types, std::size_t... I, typename... Values>
QVariantList checkedRow(std::index_sequence<I...>, Values&&... values)
{
    auto cells = std::forward_as_tuple(std::forward<Values>(values)...);
    QVariantList row;
    row.reserve(int(sizeof...(Types)));
    (row.append(AssignmentBinding<QSqlBuilder::Column<Types>>::bind(std::get<I>(std::move(cells)))), ...);
    return row;
}

// values() of both states of the typed insert, written once. A row of another arity, or
// with a value of another type than its column's, selects an overload whose only body names
// the problem in its instantiation; an accepted row goes on to the state's acceptRow().
template <typename Derived, typename... Types>
struct TypedValues
{
    template <typename... Values>
    std::enable_if_t<sizeof...(Values) != sizeof...(Types), Rejected> values(Values&&...) &&
    {
        [[maybe_unused]] constexpr Counts<sizeof...(Types), sizeof...(Values)> shown{};
        return {};
    }

    // The return type names no dependent expression of the derived class: MSVC reads a
    // trailing decltype as soon as the base is instantiated, the derived still incomplete
    template <typename... Values>
    std::enable_if_t<sizeof...(Values) == sizeof...(Types)
                         && RowsMatch<Pack<Types...>, Pack<Values...>>::value,
                     QSqlBuilder::TypedInserterPerformer<Types...>>
    values(Values&&... values) &&
    {
        return static_cast<Derived&&>(*this).acceptRow(
            checkedRow<Types...>(std::index_sequence_for<Types...>{}, std::forward<Values>(values)...));
    }

    template <typename... Values>
    std::enable_if_t<sizeof...(Values) == sizeof...(Types)
                         && !RowsMatch<Pack<Types...>, Pack<Values...>>::value,
                     Rejected>
    values(Values&&...) &&
    {
        constexpr std::size_t at = firstMismatch<Types...>(std::index_sequence_for<Types...>{}, Pack<Values...>{});
        [[maybe_unused]] constexpr ValueMismatch<at, PackAt<at, Types...>, PackAt<at, Values...>> shown{};
        return {};
    }
};

}

namespace QSqlBuilder {

// An INSERT with at least one row of values: more values(), then returning(), build() and
// execute(). It wraps the non-template InserterPerformer, which keeps the rows, the
// connection and the statement.
template <typename... Types>
class TypedInserterPerformer : public QSqlBuilderInternal::TypedValues<TypedInserterPerformer<Types...>, Types...>
{
public:
    Q_DISABLE_COPY(TypedInserterPerformer)
    TypedInserterPerformer(TypedInserterPerformer&&) = default;
    TypedInserterPerformer& operator=(TypedInserterPerformer&&) = default;

    // Checked at build like the fields
    TypedInserterPerformer returning(std::initializer_list<ColumnRef> columns) &&
    {
        return TypedInserterPerformer(std::move(m_performer).returning(columns));
    }

    QSqlBuilder::CompilationResult build() const { return m_performer.build(); }
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const { return m_performer.build(dialect); }
    QSqlBuilder::InsertResult execute() && { return std::move(m_performer).execute(); }

private:
    friend class TypedInserter<Types...>;
    friend struct QSqlBuilderInternal::TypedValues<TypedInserterPerformer<Types...>, Types...>;
    explicit TypedInserterPerformer(InserterPerformer performer) : m_performer(std::move(performer)) {}
    // Another row joins the statement's own list: nothing is rebuilt
    TypedInserterPerformer acceptRow(QVariantList row) &&
    {
        m_performer = std::move(m_performer).values(row);
        return std::move(*this);
    }

    InserterPerformer m_performer;
};

// An INSERT into the declared columns, before any values(): values() is all it takes, so
// nothing can be built or executed until a row is in. It wraps the non-template Inserter.
template <typename... Types>
class TypedInserter : public QSqlBuilderInternal::TypedValues<TypedInserter<Types...>, Types...>
{
    static_assert(sizeof...(Types) > 0, "an INSERT names at least one column");

public:
    Q_DISABLE_COPY(TypedInserter)
    // Offline: values(), then build(), PostgreSQL by default
    TypedInserter(const TableRef& table, const Column<Types>&... columns)
        : m_inserter(nullptr, table, QSqlBuilderInternal::references(columns...)) {}
    TypedInserter(TypedInserter&&) = default;
    TypedInserter& operator=(TypedInserter&&) = default;

private:
    // Qualified: an unqualified friend names a class of the enclosing namespace, here a
    // QSqlBuilder::Query that would never be defined
    friend class ::Query;
    friend struct QSqlBuilderInternal::TypedValues<TypedInserter, Types...>;
    TypedInserter(std::shared_ptr<QueryContext> context, TableRef table, QList<ColumnRef> fields)
        : m_inserter(std::move(context), std::move(table), std::move(fields)) {}
    TypedInserterPerformer<Types...> acceptRow(QVariantList row) &&
    {
        return TypedInserterPerformer<Types...>(std::move(m_inserter).values(row));
    }

    Inserter m_inserter;
};

}
