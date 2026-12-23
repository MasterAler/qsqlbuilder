#pragma once

#include <memory>
#include <QString>
#include <type_traits>
#include <utility>

#include "ExecutionResult.h"
#include "Where.h"
QT_FORWARD_DECLARE_CLASS(Query)
struct QueryContext;
namespace QSqlBuilderInternal { struct DialectTraits; }

/*!
 * \brief The Updater class
 * is an UPDATE query generator. Works as all the
 * other generators, supports clauses.
 * Without where() the statement would rewrite every row of the table, so it is
 * refused until allRows() allows exactly that.
 *
 * Two forms share the class:
 * - the legacy one, \c update(values) or \c Updater(table, values): a trusted SQL
 *   target string and a QVariantMap, bound in key order;
 * - the structured one, \c update(table) or \c Updater(TableRef): a quoted table
 *   reference and \c set(column, value) assignments in call order.
 */
class Updater
{
    Q_DISABLE_COPY(Updater)
public:
    /*!
     * \brief Updater       -- constructor of the generator, don't use it manually
     * \param q             -- the Query class, that created it. It is only read here: the generator
     *                         keeps a shared execution context, not the Query pointer, and stays
     *                         valid after the Query is destroyed or moved from
     * \param updateValues  -- map of values like in "...SET column_name = 'value',...", maps
     * (obviously) column names on values being set
     */
    Updater(const Query* q, const QVariantMap& updateValues);
    Updater(const QString& table, const QVariantMap& updateValues);

    /*!
     * \brief Updater   -- the structured form for set(), compiled offline; build() takes a
     *                     dialect, and a Query hands over the connection with update(table)
     * \param table      -- the table to update; an aliased one fails to build on every dialect
     */
    explicit Updater(QSqlBuilder::TableRef table);
    ~Updater();

    Updater(Updater&&);
    Updater& operator=(Updater&&);

    Updater set(const QString& column, const QVariant& value) &&;

    /*!
     * \brief set       -- adds "column = value" to SET, in call order
     * \param column    -- a column reference of the target table
     * \param value     -- the value to bind
     * \return          -- this generator as rvalue to be reused
     * A plain ColumnRef takes any QVariant. A Column<T> (Column.h) takes the values
     * of its type by the rules of its comparisons, and sqlNull for a NULL of that
     * type; a value of another type does not compile. SET binds its values in call
     * order, before the WHERE ones. The assignment names must belong to the target
     * and be distinct, or the build fails; they are rendered unqualified.
     * On the QVariantMap form the build fails: set() needs update(table).
     */
    template <typename Column, typename Value,
              std::enable_if_t<QSqlBuilderInternal::AssignmentBinding<std::decay_t<Column>>::template accepts<Value>(),
                               int> = 0>
    Updater set(const Column& column, Value&& value) &&
    {
        assign(QSqlBuilder::ColumnRef(column),
               QSqlBuilderInternal::AssignmentBinding<std::decay_t<Column>>::bind(std::forward<Value>(value)));
        return std::move(*this);
    }

    // A Column<T> with a value of another type. An overload of its own, so that the
    // plain ColumnRef never takes over and binds the value as an untyped QVariant.
    template <typename Column, typename Value,
              std::enable_if_t<QSqlBuilderInternal::AssignmentBinding<std::decay_t<Column>>::typed
                                   && !QSqlBuilderInternal::AssignmentBinding<std::decay_t<Column>>::template accepts<Value>(),
                               int> = 0>
    QSqlBuilderInternal::Rejected set(const Column&, Value&&) &&
    {
        static_assert(QSqlBuilderInternal::AlwaysFalse<Value>::value,
                      "a typed column takes values of its own type: an integer column the integers "
                      "it can hold, a bool column bool, a text column strings, and sqlNull for a NULL. "
                      "For an untyped QVariant pass the column as a plain ColumnRef: "
                      "set(QSqlBuilder::ColumnRef(column), variant)");
        return {};
    }

    // Anything else: no column reference, or a plain ColumnRef with nothing it can bind.
    // sqlNull is one of those: a plain reference has no type to give it.
    template <typename Column, typename Value,
              std::enable_if_t<!QSqlBuilderInternal::AssignmentBinding<std::decay_t<Column>>::typed
                                   && !QSqlBuilderInternal::AssignmentBinding<std::decay_t<Column>>::template accepts<Value>()
                                   && !(std::is_convertible_v<const Column&, QString> &&
                                        std::is_convertible_v<Value&&, QVariant>),
                               int> = 0>
    QSqlBuilderInternal::Rejected set(const Column&, Value&&) &&
    {
        static_assert(QSqlBuilderInternal::AlwaysFalse<Value>::value,
                      "set() takes a column name or reference and a value it can bind: "
                      "a name or plain ColumnRef takes any QVariant, and sqlNull takes its type from "
                      "a Column<T> (Column.h). For a NULL through a plain ColumnRef bind a typed "
                      "NULL QVariant, as in QVariant(QMetaType::fromType<QString>())");
        return {};
    }

    /*!
     * \brief where     -- "WHERE ..." clause (see OP namespace for details)
     * \param clause    -- some aggregated clause
     * \return          -- this generator as rvalue to be reused
     */
    Updater where(OP::Clause&& clause) &&;

    /*!
     * \brief allRows    -- allows the UPDATE to target every row of the table
     * \return           -- this generator as rvalue to be reused
     * Without it, an UPDATE that has no where() fails to compile.
     */
    Updater allRows() &&;

    QSqlBuilder::CompilationResult build() const;
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const;

    /*!
     * \brief perform   -- executes the generated query
     * \return          -- success/failure of the query (affected rows > 0)
     */
    bool perform() &&;

    /*!
     * \brief execute   -- executes the generated query
     * \return          -- the affected-row count, zero included, or the error
     */
    QSqlBuilder::ExecutionResult execute() &&;

private:
    friend class Query;
    Updater(const Query* q, QSqlBuilder::TableRef table);
    // Where set() ends up once the value is bound, away from the template
    void assign(QSqlBuilder::ColumnRef column, QVariant value);
    QSqlBuilder::CompilationResult build(const QSqlBuilderInternal::DialectTraits& traits) const;
    struct UpdaterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<UpdaterPrivate> impl;
};
