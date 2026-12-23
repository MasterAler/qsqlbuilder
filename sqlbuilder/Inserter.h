#pragma once

#include <initializer_list>
#include <memory>
#include <type_traits>
#include <utility>
#include "CompiledQuery.h"
#include "Dialect.h"
#include "InsertResult.h"
#include "SqlReferences.h"

QT_FORWARD_DECLARE_CLASS(Query)
QT_FORWARD_DECLARE_CLASS(InserterPerformer)
struct QueryContext;
namespace QSqlBuilderInternal { struct DialectTraits; }
namespace QSqlBuilder
{
template <typename... Types> class TypedInserter;
}

/*!
 * \brief The Inserter class
 * is a INSERT SQL query generator. Two classes are
 * used, so that performing a query without providing values is not possible.
 *
 * Two forms share the class:
 * - the legacy one, \c insert(fields) or \c Inserter(table, fields): a trusted SQL
 *   target string and field names rendered as given;
 * - the structured one: a quoted table and columns, validated like UPDATE.
 *   Both dynamic and typed INSERT use it.
 */
class Inserter
{
    Q_DISABLE_COPY(Inserter)
public:
    /*!
     * \brief Inserter  -- constructor, obviously
     * \param q         -- the Query class, that created it. It is only read here: the generator
     *                     keeps a shared execution context, not the Query pointer, and stays
     *                     valid after the Query is destroyed or moved from
     * \param fields    -- list of column names in INSERT INTO tbl (...)
     */
    Inserter(const Query* q, const QStringList& fields);
    Inserter(const QString& table, const QStringList& fields);
    // returning: a trusted RETURNING expression, or a key column name for SQL Server's OUTPUT INSERTED.
    Inserter(const QString& table, const QStringList& fields, const QString& returning);
    ~Inserter();

    Inserter(Inserter&&);
    Inserter& operator=(Inserter&&);

    /*!
     * \brief values    -- adds list of values to be inserted to the generator
     * \param data      -- list of inserted values, shoul match by count the number of fields
     * \return          -- returns similar generator, but with the ability to execute the query
     */
    InserterPerformer values(const QVariantList& data) &&;

private:
    friend class Query;
    template <typename... Types> friend class QSqlBuilder::TypedInserter;
    Inserter(std::shared_ptr<QueryContext> context, QSqlBuilder::TableRef table, const QStringList& fields);
    Inserter(std::shared_ptr<QueryContext> context, QSqlBuilder::TableRef table, QList<QSqlBuilder::ColumnRef> fields);

    struct InserterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<InserterPrivate> impl;

    friend class InserterPerformer;
};

/*******************************************************************************************/

/*!
 * \brief The InserterPerformer class
 * is another internal class, similar to Inserter, but
 * alredy propagated with some values, so it can execute the query.
 * Supports adding more values, like in VALUES(...),(...),(...)
 */
class InserterPerformer
{
    Q_DISABLE_COPY(InserterPerformer)
public:
    ~InserterPerformer();

    /*!
     * \brief InserterPerformer -- move-construncts the class from Inserter
     * \param inserter          -- Inserter class to be constructed from
     */
    InserterPerformer(Inserter&& inserter);

    InserterPerformer(InserterPerformer&&);
    InserterPerformer& operator=(InserterPerformer&&);

    /*!
     * \brief values    -- adds list of values to be inserted to the generator
     * \param data      -- list of inserted values, shoul match by count the number of fields
     * \return          -- returns this generator, so that more values can be added
     */
    InserterPerformer values(const QVariantList& data) &&;

    InserterPerformer returning(QStringList columns) &&;
    InserterPerformer returning(std::initializer_list<QSqlBuilder::ColumnRef> columns) &&;

    // Deduction keeps a braced list of QString arguments out of QList<ColumnRef>.
    template <typename Column, std::enable_if_t<std::is_same_v<Column, QSqlBuilder::ColumnRef>, int> = 0>
    InserterPerformer returning(QList<Column> columns) &&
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
    InserterPerformer returningColumns(QList<QSqlBuilder::ColumnRef> columns) &&;
    QSqlBuilder::CompilationResult compile(const QSqlBuilderInternal::DialectTraits& traits,
                                          const std::optional<QString>& legacyReturning) const;

    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<Inserter::InserterPrivate> impl;
};
