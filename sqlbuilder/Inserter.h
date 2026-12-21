#pragma once

#include <memory>
#include "CompiledQuery.h"
#include "Dialect.h"
#include "InsertResult.h"

QT_FORWARD_DECLARE_CLASS(Query)
QT_FORWARD_DECLARE_CLASS(InserterPerformer)
struct QueryContext;
namespace QSqlBuilderInternal { struct DialectTraits; }

/*!
 * \brief The Inserter class
 * is a INSERT SQL query generator. Two classes are
 * used, so that performing a query without providing values is not possible.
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
    QSqlBuilder::CompilationResult build() const;
    QSqlBuilder::CompilationResult build(QSqlBuilder::Dialect dialect) const;
    QSqlBuilder::InsertResult execute() &&;

    /*!
     * \brief perform   -- executes the legacy integer-returning query
     * \return          -- list of inserted records' ids  or empty list on failure,
     * also check Query's hasError() if you want to ensure the result
     */
    QList<int> perform() &&;

private:
    QSqlBuilder::CompilationResult compile(const QSqlBuilderInternal::DialectTraits& traits,
                                          const std::optional<QString>& legacyReturning) const;

    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<Inserter::InserterPrivate> impl;
};
