#pragma once

#include <type_traits>
#include <utility>

#include "../SqlReferences.h"

namespace QSqlBuilder::detail {

// False for every T, and dependent on them, so that a static_assert waits for instantiation.
template <typename... Ts>
struct AlwaysFalse : std::false_type {};

// What set() refuses a column and a value with: the call does not compile. The
// type is there so that a declaration can tell the refusal from a match.
struct Rejected {};

// How set() takes the value of a column reference: a plain ColumnRef binds any
// QVariant, as the dynamic form does, and takes no sqlNull, having no type to
// give it. ColumnTraits.h specializes this for Column<T>.
template <typename Column, typename = void>
struct AssignmentBinding
{
    static constexpr bool typed = false;

    template <typename Value>
    static constexpr bool accepts()
    {
        return std::is_base_of_v<QSqlBuilder::ColumnRef, Column>
            && std::is_convertible_v<const Value&, QVariant>;
    }

    template <typename Value>
    static QVariant bind(Value&& value)
    {
        return std::forward<Value>(value);
    }
};

}
