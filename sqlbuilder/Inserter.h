#pragma once

#include <initializer_list>
#include <memory>
#include <type_traits>
#include <utility>
#include "CompiledQuery.h"
#include "Dialect.h"
#include "InsertResult.h"
#include "SqlReferences.h"

class RowInserter;
struct QueryContext;
namespace QSqlBuilderInternal { struct DialectTraits; }
namespace QSqlBuilder
{
template <typename... Types> class TypedInserter;
}

/*!
 * \brief The Inserter class
 * is a INSERT SQL query generator. Two classes are
 * used, so that executing a query without providing values is not possible.
 *
 * The target is a table reference and the fields column references, both
 * rendered as identifiers. The shorthand gives names, one identifier each;
 * insert(table, references) and the typed insert give the table's own references.
 * This is the state before the first row: it takes values() alone; build()
 * and execute() are on the RowInserter that returns.
 */
class Inserter
{
    Q_DISABLE_COPY(Inserter)
public:
    /*!
     * \brief Inserter  -- the offline form, compiled with build(); build() takes a dialect,
     *                     PostgreSQL by default
     * \param table     -- the table to insert into: one identifier
     * \param fields    -- column names, one identifier each
     */
    Inserter(const QString& table, const QStringList& fields);
    ~Inserter();

    Inserter(Inserter&&) noexcept;
    Inserter& operator=(Inserter&&) noexcept;

    /*!
     * \brief values    -- adds list of values to be inserted to the generator
     * \param data      -- list of inserted values, shoul match by count the number of fields
     * \return          -- the generator with its first row, the state that build() and
     *                     execute() are on
     */
    RowInserter values(const QVariantList& data) &&;

private:
    friend class Query;
    template <typename... Types> friend class QSqlBuilder::TypedInserter;
    Inserter(std::shared_ptr<QueryContext> context, QSqlBuilder::TableRef table, const QStringList& fields);
    Inserter(std::shared_ptr<QueryContext> context, QSqlBuilder::TableRef table, QList<QSqlBuilder::ColumnRef> fields);

    struct InserterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<InserterPrivate> impl;

    friend class RowInserter;
};

/*******************************************************************************************/

/*!
 * \brief The RowInserter class
 * is an INSERT with at least one row of values in it, the state Inserter::values()
 * returns, and the only way to one: its constructor from an Inserter is Inserter's own.
 * It takes more rows, returning(), build() and execute(); none of them exists
 * before a row is in.
 */
class RowInserter
{
    Q_DISABLE_COPY(RowInserter)
public:
    ~RowInserter();

    RowInserter(RowInserter&&) noexcept;
    RowInserter& operator=(RowInserter&&) noexcept;

    /*!
     * \brief values    -- adds list of values to be inserted to the generator
     * \param data      -- list of inserted values, shoul match by count the number of fields
     * \return          -- returns this generator, so that more values can be added
     */
    RowInserter values(const QVariantList& data) &&;

    RowInserter returning(QStringList columns) &&;
    RowInserter returning(std::initializer_list<QSqlBuilder::ColumnRef> columns) &&;

    // Deduction keeps a braced list of QString arguments out of QList<ColumnRef>.
    template <typename Column, std::enable_if_t<std::is_same_v<Column, QSqlBuilder::ColumnRef>, int> = 0>
    RowInserter returning(QList<Column> columns) &&
    {
        return std::move(*this).returningColumns(std::move(columns));
    }
    QSqlBuilder::CompilationResult build() const;
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const;

    /*!
     * \brief execute   -- executes the generated query
     * \return          -- the affected-row count or -1 where the driver reports none for a
     *                     statement that returned columns, and the rows of an explicit
     *                     returning(), each a map from the requested column name to its
     *                     value; or the error. No key is asked for or discovered
     */
    QSqlBuilder::InsertResult execute() &&;

private:
    friend class Inserter;
    // For Inserter::values() alone, which puts the first row in right after: nothing else
    // makes a RowInserter
    RowInserter(Inserter&& inserter) noexcept;
    RowInserter returningColumns(QList<QSqlBuilder::ColumnRef> columns) &&;
    QSqlBuilder::CompilationResult compile(const QSqlBuilderInternal::DialectTraits& traits) const;

    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<Inserter::InserterPrivate> impl;
};
