#pragma once

#include <memory>
#include <QVariant>

#include "Where.h"
#include "SelectResult.h"
QT_FORWARD_DECLARE_CLASS(Query)
struct QueryContext;
namespace QSqlBuilderInternal { struct DialectTraits; }

//--------------------------- *** helpers go here *** ----------------------------------//

/*!
 * \brief The Join class
 * is a convenient wrapper for JOIN
 * type enum. Most common are supported.
 */
class Join
{
    Q_GADGET
public:
    /*!
     * \brief The JoinType enum
     * (surprise) enums JOIN types
     */
    enum JoinType
    {
        INNER, // INNER JOIN
        LEFT,  // LEFT JOIN
        RIGHT, // RIGHT JOIN
        CROSS  // CROSS JOIN (if supported)
    };
    Q_ENUM(JoinType)
};

//---

/*!
 * \brief The Order class
 * is a convenient wrapper for ORDER BY
 * type enum. Most common are supported.
 */
class Order
{
    Q_GADGET
public:
    /*!
     * \brief The OrderType enum
     * (surprise) enums ORDER BY options
     */
    enum OrderType
    {
        ASC, // ORDER BY *ASC*
        DESC // ORDER BY *DESC*
    };
    Q_ENUM(OrderType)
};

/***************************************************************************************/

/*!
 * \brief The Selector class
 * is the most complex generator class, the SELECT query generator.
 * where() and having() replace their clause; join(), orderBy() and groupBy()
 * accumulate their terms in call order, and distinct() is idempotent.
 * Use Projection for explicit aliases and trusted expressions.
 */
class Selector
{
    Q_DISABLE_COPY(Selector)
public:
    /*!
     * \brief Selector  -- constructor of the generator, don't use it manually
     * \param q         -- the Query class, that created it. It is only read here: the generator
     *                     keeps a shared execution context, not the Query pointer, and stays
     *                     valid after the Query is destroyed or moved from
     * \param fields    --list of column names in SELECT ... FROM
     */
    explicit Selector(const Query* q, const QStringList& fields);

    /*!
     * \brief Selector  -- the offline shorthand: compiled with build(), PostgreSQL by default,
     *                     or with build(dialect)
     * \param table     -- the table to read, one identifier
     * \param fields    -- column names, one identifier each; for every column of the table
     *                     select it with a TableRef and RawSql("*")
     */
    Selector(const QString& table, const QStringList& fields);
    Selector(QSqlBuilder::TableRef table, QList<QSqlBuilder::Projection> fields);
    ~Selector();

    Selector(Selector&&);
    Selector& operator=(Selector&&);

    /*!
     * \brief join                      -- adds "JOIN ..." part
     * \param otherTable                -- the table to join, alias it for a self-join
     * \param on                        -- ON predicate; it may reference the new table and any table
     *                                     introduced earlier. Qualify its columns with table references:
     *                                     the database resolves bare names and reports ambiguous ones
     * \param joinType                  -- INNER/LEFT/RIGHT join type. Use crossJoin() for CROSS.
     * \return                          -- this generator as rvalue to be reused
     */
    Selector join(QSqlBuilder::TableRef otherTable, OP::Clause on, Join::JoinType joinType = Join::INNER) &&;
    Selector crossJoin(QSqlBuilder::TableRef otherTable) &&;

    /*!
     * \brief where     -- "WHERE ..." clause (see OP namespace for details)
     * \param clause    -- some aggregated clause
     * \return          -- this generator as rvalue to be reused
     */
    Selector where(OP::Clause clause) &&;

    /*!
     * \brief limit -- "LIMIT x" part
     * \param count -- limit value
     * \return      -- this generator as rvalue to be reused
     */
    Selector limit(int count) &&;

    /*!
     * \brief orderBy       -- "ORDER BY ..." part; each call appends its term, in call order,
     *                         with its own direction, and both overloads mix
     * \param field         -- trusted sort expression, without bind markers; a blank one fails compilation
     * \param selectOrder   -- ASC/DESC order type
     * \return              -- this generator as rvalue to be reused
     */
    Selector orderBy(const QString& field, Order::OrderType selectOrder) &&;
    // A column reference, a declared column included: quoted and qualified like a projection,
    // with the table or its alias when the name is bare and nothing is joined.
    Selector orderBy(const QSqlBuilder::ColumnRef& column, Order::OrderType selectOrder) &&;
    // An aggregate, for a grouped SELECT: its column rendered as the projection's.
    Selector orderBy(const QSqlBuilder::Aggregate& aggregate, Order::OrderType selectOrder) &&;

    /*!
     * \brief groupBy   -- "GROUP BY ..." part; each call appends its term, in call order,
     *                     and both overloads mix
     * \param field     -- trusted column name or expression; a blank one fails compilation
     * \return          -- this generator as rvalue to be reused
     */
    Selector groupBy(const QString& field) &&;
    // A column reference, a declared column included: quoted and qualified like a projection.
    Selector groupBy(const QSqlBuilder::ColumnRef& column) &&;

    /*!
     * \brief distinct   -- "SELECT DISTINCT"; a second call changes nothing
     * \return           -- this generator as rvalue to be reused
     */
    Selector distinct() &&;

    /*!
     * \brief having        -- "HAVING ..." part
     * \param havingClause  -- trusted SQL predicate, without bind markers
     * \return              -- this generator as rvalue to be reused
     */
    Selector having(const QString& havingClause) &&;
    // The same predicates as where(), and the aggregate ones beside them, COUNT() >= 5; a
    // WHERE or an ON predicate refuses an aggregate at build time.
    Selector having(OP::Clause clause) &&;

    /*!
     * \brief offset    -- "... OFFSET x" part. A page on SQL Server needs orderBy(),
     *                     and a negative offset fails compilation there
     * \param offset    -- offset value
     * \return          -- this generator as rvalue to be reused
     */
    Selector offset(int offset) &&;

    QSqlBuilder::CompilationResult build() const;
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const;

    /*!
     * \brief execute   -- executes the query on the connection of the Query it was created from
     * \return          -- the rows, each a map from result column name to value, or the error
     *                     that stopped the statement; a SELECT is a collection of rows whatever
     *                     its LIMIT, and one that matches nothing succeeds with none
     * \throws std::logic_error for a builder that has no Query: it can only be compiled
     */
    QSqlBuilder::SelectResult execute() &&;

private:
    friend class Query;
    Selector(const Query* q, QSqlBuilder::TableRef table);
    Selector(const Query* q, QSqlBuilder::TableRef table, QList<QSqlBuilder::Projection> fields);
    QSqlBuilder::CompilationResult build(const QSqlBuilderInternal::DialectTraits& traits) const;
    QSqlBuilder::CompilationResult compile(const QList<QSqlBuilder::Projection>& fields,
                                         const QSqlBuilderInternal::DialectTraits& traits) const;

    struct SelectorPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<SelectorPrivate> impl;
};
