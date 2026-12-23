#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QVariant>

#include <type_traits>
#include <utility>

#include "AssignmentBinding.h"

namespace QSqlBuilder {

template <typename T> class Column;

namespace detail {

// A type handed to a constexpr function as a value.
template <typename T>
struct Type {};

// The types the Qt SQL drivers bind natively.
template <typename T>
inline constexpr bool isBindable = std::is_same_v<T, bool> || std::is_same_v<T, int>
                                   || std::is_same_v<T, uint> || std::is_same_v<T, qlonglong>
                                   || std::is_same_v<T, qulonglong> || std::is_same_v<T, double>
                                   || std::is_same_v<T, QString> || std::is_same_v<T, QByteArray>
                                   || std::is_same_v<T, QDate> || std::is_same_v<T, QTime>
                                   || std::is_same_v<T, QDateTime>;

// Without bool and the character types.
template <typename T>
inline constexpr bool isInteger = std::is_integral_v<T> && !std::is_same_v<T, bool>
                                  && !std::is_same_v<T, char> && !std::is_same_v<T, wchar_t>
                                  && !std::is_same_v<T, char16_t> && !std::is_same_v<T, char32_t>
#if defined(__cpp_char8_t)
                                  && !std::is_same_v<T, char8_t>
#endif
    ;

// The values U a column of type T takes: the same type; for an integer column the integers
// it can hold, the whole range of them, so nothing signed goes to an unsigned column; for
// a bool column nothing but bool; for a double column floating-point values and integers
// up to 32 bits; for a text column what Qt makes a QString from, string literals
// included, but no number and no null pointer.
template <typename T, typename U>
constexpr bool valueRule(Type<T>, Type<U>)
{
    if constexpr (std::is_same_v<T, U>)
        return true;
    else if constexpr (isInteger<T> && isInteger<U>)
        return std::is_signed_v<U> ? (std::is_signed_v<T> && sizeof(T) >= sizeof(U))
                                   : (sizeof(T) > sizeof(U)
                                      || (sizeof(T) == sizeof(U) && !std::is_signed_v<T>));
    else if constexpr (std::is_same_v<T, double>)
        return std::is_floating_point_v<U> || (isInteger<U> && sizeof(U) <= sizeof(int));
    else if constexpr (std::is_same_v<T, QString>)
        return std::is_convertible_v<U, QString> && !std::is_arithmetic_v<U> && !std::is_null_pointer_v<U>;
    else
        return false;
}

template <typename T, typename U>
inline constexpr bool acceptsValue = valueRule(Type<T>{}, Type<std::decay_t<U>>{});

// Columns compare when their types are the same or both are integers.
template <typename T, typename U>
inline constexpr bool comparableColumns = std::is_same_v<T, U> || (isInteger<T> && isInteger<U>);

// The SQL NULL of type T, for sqlNull: a null QVariant of that type, on Qt 5 and Qt 6 alike.
template <typename T>
QVariant typedNull()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QVariant(QMetaType::fromType<T>());
#else
    // QVariant takes a type by its QVariant::Type only, which the built-in QMetaType ids share
    return QVariant(static_cast<QVariant::Type>(qMetaTypeId<T>()));
#endif
}

// set() on a Column<T>: the value rules of the comparisons above, bound as the declared
// type, and sqlNull as that type's NULL.
template <typename T>
struct AssignmentBinding<QSqlBuilder::Column<T>>
{
    static constexpr bool typed = true;

    template <typename Value>
    static constexpr bool accepts()
    {
        return acceptsValue<T, Value> || std::is_same_v<std::decay_t<Value>, QSqlBuilder::SqlNull>;
    }

    template <typename Value>
    static QVariant bind(Value&& value)
    {
        if constexpr (std::is_same_v<std::decay_t<Value>, QSqlBuilder::SqlNull>)
            return typedNull<T>();
        else
            return QVariant::fromValue(static_cast<T>(std::forward<Value>(value)));
    }
};

}

}
