#pragma once

#include <initializer_list>
#include <type_traits>
#include <utility>

#include "Where.h"
#include "detail/ColumnTraits.h"

namespace QSqlBuilder {

// The table `name`, qualified by alias, or by its own name when the alias is empty.
inline TableRef aliased(QString name, const QString& alias)
{
    return alias.isEmpty() ? TableRef(std::move(name)) : TableRef(std::move(name)).as(alias);
}

// A ColumnRef that also knows the C++ type of its values. It is the reference it derives
// from, so it goes wherever a ColumnRef goes and compiles to the same SQL, and it takes
// typed comparisons besides: values of its own type, and columns of a compatible type.
// A typed UPDATE assigns to it by the same rules: set(column, value) with a value of the
// column's type, or sqlNull for a NULL of that type; a typed INSERT checks its rows by them.
// What the compiler checks ends there: whether the database has the column, and whether
// its type agrees, it decides itself, as with table["name"].
template <typename T>
class Column final : public ColumnRef
{
    static_assert(detail::isBindable<T>,
                  "Column<T>: T must be a type the Qt SQL drivers bind natively; use ColumnRef otherwise");

public:
    using value_type = T;

    Column(const TableRef& table, QString name)
        : ColumnRef(table[std::move(name)]) {}

    OP::Clause isNull() const { return OP::IS_NULL(*this); }
    OP::Clause isNotNull() const { return !isNull(); }

    // LIKE for a text column: the pattern is bound as given, and the wildcards, the
    // escaping and the case sensitivity are the caller's and the database's. Another
    // column, or another kind of pattern, selects a refusal that names the rule.
    template <typename Pattern>
    std::enable_if_t<std::is_same_v<T, QString> && detail::acceptsValue<QString, Pattern>, OP::Clause>
    like(Pattern&& pattern) const
    {
        return OP::LIKE(*this, QVariant::fromValue(static_cast<value_type>(std::forward<Pattern>(pattern))));
    }

    template <typename Pattern>
    std::enable_if_t<!(std::is_same_v<T, QString> && detail::acceptsValue<QString, Pattern>),
                     detail::Rejected>
    like(Pattern&&) const
    {
        static_assert(detail::AlwaysFalse<T, Pattern>::value,
                      "like() is for a text column, Column<QString>, and takes a string pattern. For another "
                      "column, or another kind of pattern, use OP::LIKE(column, variant)");
        return {};
    }

    // Both bounds inclusive, each checked by the value rules of the comparisons and bound
    // as the column's type, in caller order; one of another type selects a refusal.
    template <typename Low, typename High>
    std::enable_if_t<detail::acceptsValue<T, Low> && detail::acceptsValue<T, High>,
                     OP::Clause>
    between(Low&& low, High&& high) const
    {
        return OP::BETWEEN(*this,
                           QVariant::fromValue(static_cast<value_type>(std::forward<Low>(low))),
                           QVariant::fromValue(static_cast<value_type>(std::forward<High>(high))));
    }

    template <typename Low, typename High>
    std::enable_if_t<!(detail::acceptsValue<T, Low> && detail::acceptsValue<T, High>),
                     detail::Rejected>
    between(Low&&, High&&) const
    {
        static_assert(detail::AlwaysFalse<T, Low, High>::value,
                      "between() takes each bound as a value of the column's own type: an integer column the "
                      "integers it can hold, a bool column bool, a text column strings. For another type use "
                      "OP::BETWEEN(column, low, high)");
        return {};
    }

    // A list held in a QList<T>; a braced list goes to the overloads below.
    template <typename List,
              typename = std::enable_if_t<std::is_convertible_v<const List&, const QList<value_type>&>>>
    OP::Clause in(const List& values) const
    {
        QVariantList bound;
        for (const auto& value : values)
            bound.append(QVariant::fromValue(value));
        return OP::IN(*this, bound);
    }

    // A braced list of values of one type the column takes, an empty list included;
    // QStrings go to the next one.
    template <typename U = value_type, typename = std::enable_if_t<!std::is_same_v<U, QString>>>
    OP::Clause in(std::initializer_list<U> values) const
    {
        static_assert(detail::acceptsValue<T, U>,
                      "in() and notIn() take values of the column's own type: an integer column the "
                      "integers it can hold, a bool column bool, a double column floating-point values "
                      "and integers up to 32 bits. For another type use OP::IN(column, variants) or "
                      "OP::NOT_IN(column, variants)");
        QVariantList bound;
        for (const U& value : values)
            bound.append(QVariant::fromValue(static_cast<value_type>(value)));
        return OP::IN(*this, bound);
    }

    // A braced list of strings for a text column: literals of any length and QStrings mix.
    // Taken as a QList because a braced list deduces one element type only.
    OP::Clause in(const QList<QString>& values) const
    {
        static_assert(std::is_same_v<value_type, QString>,
                      "a braced list of strings fits a QString column; another column takes its own "
                      "kind of values in the list, or a QList<T>");
        QVariantList bound;
        for (const auto& value : values)
            bound.append(QVariant::fromValue(value));
        return OP::IN(*this, bound);
    }

    // NOT IN: the same three list forms and value checks as in(), each the negation of
    // its clause. An empty list is true for every row, a NULL too, with nothing bound: as
    // the only filter of a write it takes the whole table.
    template <typename List,
              typename = std::enable_if_t<std::is_convertible_v<const List&, const QList<value_type>&>>>
    OP::Clause notIn(const List& values) const
    {
        return !in(values);
    }

    template <typename U = value_type, typename = std::enable_if_t<!std::is_same_v<U, QString>>>
    OP::Clause notIn(std::initializer_list<U> values) const
    {
        return !in(values);
    }

    OP::Clause notIn(const QList<QString>& values) const
    {
        return !in(values);
    }

    OP::Clause operator<(const value_type& value) const { return OP::LT(*this, QVariant::fromValue(value)); }
    OP::Clause operator<=(const value_type& value) const { return OP::LE(*this, QVariant::fromValue(value)); }
    OP::Clause operator>(const value_type& value) const { return OP::GT(*this, QVariant::fromValue(value)); }
    OP::Clause operator>=(const value_type& value) const { return OP::GE(*this, QVariant::fromValue(value)); }

    template <typename U>
    OP::Clause operator==(const Column<U>& other) const
    {
        static_assert(detail::comparableColumns<T, U>,
                      "columns compare only when their types match or both are integers");
        return QSqlBuilder::operator==(*this, other);
    }

    template <typename U>
    OP::Clause operator!=(const Column<U>& other) const
    {
        static_assert(detail::comparableColumns<T, U>,
                      "columns compare only when their types match or both are integers");
        return QSqlBuilder::operator!=(*this, other);
    }

    // A value of another type would still convert to QVariant, so it gets named here.
    template <typename U, typename = std::enable_if_t<!detail::acceptsValue<T, U>
                                                      && !std::is_base_of_v<ColumnRef, std::decay_t<U>>>>
    OP::Clause operator==(const U&) const { return rejects<U>(); }
    template <typename U, typename = std::enable_if_t<!detail::acceptsValue<T, U>
                                                      && !std::is_base_of_v<ColumnRef, std::decay_t<U>>>>
    OP::Clause operator!=(const U&) const { return rejects<U>(); }
    template <typename U, typename = std::enable_if_t<!detail::acceptsValue<T, U>
                                                      && !std::is_base_of_v<ColumnRef, std::decay_t<U>>>>
    OP::Clause operator<(const U&) const { return rejects<U>(); }
    template <typename U, typename = std::enable_if_t<!detail::acceptsValue<T, U>
                                                      && !std::is_base_of_v<ColumnRef, std::decay_t<U>>>>
    OP::Clause operator<=(const U&) const { return rejects<U>(); }
    template <typename U, typename = std::enable_if_t<!detail::acceptsValue<T, U>
                                                      && !std::is_base_of_v<ColumnRef, std::decay_t<U>>>>
    OP::Clause operator>(const U&) const { return rejects<U>(); }
    template <typename U, typename = std::enable_if_t<!detail::acceptsValue<T, U>
                                                      && !std::is_base_of_v<ColumnRef, std::decay_t<U>>>>
    OP::Clause operator>=(const U&) const { return rejects<U>(); }

    // A value on the left: 100 < u.id is u.id > 100.
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator<(U&& value, const Column& column)
    {
        return column > std::forward<U>(value);
    }
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator<=(U&& value, const Column& column)
    {
        return column >= std::forward<U>(value);
    }
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator>(U&& value, const Column& column)
    {
        return column < std::forward<U>(value);
    }
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator>=(U&& value, const Column& column)
    {
        return column <= std::forward<U>(value);
    }

    // Equality on both sides, the same parameter form and the same OP helper. C++20 also
    // tries each operator with the operands swapped; a written candidate wins that tie
    // against a swapped one only when the two look alike.
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator==(const Column& column, U&& value)
    {
        return OP::EQ(column, QVariant::fromValue(static_cast<value_type>(std::forward<U>(value))));
    }
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator==(U&& value, const Column& column)
    {
        return OP::EQ(column, QVariant::fromValue(static_cast<value_type>(std::forward<U>(value))));
    }
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator!=(const Column& column, U&& value)
    {
        return OP::NEQ(column, QVariant::fromValue(static_cast<value_type>(std::forward<U>(value))));
    }
    template <typename U, typename = std::enable_if_t<detail::acceptsValue<T, U>>>
    friend OP::Clause operator!=(U&& value, const Column& column)
    {
        return OP::NEQ(column, QVariant::fromValue(static_cast<value_type>(std::forward<U>(value))));
    }

private:
    template <typename U>
    OP::Clause rejects() const
    {
        static_assert(detail::AlwaysFalse<U>::value,
                      "a typed column takes values of its own type: an integer column the integers "
                      "it can hold, a bool column bool, a text column strings. For another type use "
                      "the OP helper with the column, as in OP::EQ(column, variant)");
        return OP::Clause::trustedSql(QString());
    }
};

}
