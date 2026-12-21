#pragma once

#include <memory>
#include <QString>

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
    ~Updater();

    Updater(Updater&&);
    Updater& operator=(Updater&&);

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
    QSqlBuilder::CompilationResult build(const QSqlBuilderInternal::DialectTraits& traits) const;
    struct UpdaterPrivate;
    std::shared_ptr<QueryContext> m_context;
    std::unique_ptr<UpdaterPrivate> impl;
};

