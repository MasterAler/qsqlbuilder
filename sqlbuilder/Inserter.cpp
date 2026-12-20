#include "Inserter.h"
#include "Query.h"
#include "QueryContext.h"
#include "Where.h"

#include <QSqlQuery>
#include <QSqlError>

struct Inserter::InserterPrivate
{
    InserterPrivate(const std::shared_ptr<QueryContext>& context, const QStringList& fields)
        : m_context(context)
        , m_fields(fields)
    {}

    std::shared_ptr<QueryContext> m_context;
    const QStringList   m_fields;

    QList<QVariantList> m_data;
};

/***************************************************************************************/

const QString Inserter::INSERT_SQL { "INSERT INTO %1 %2 VALUES %3 RETURNING %4;" };

Inserter::Inserter(const Query* q, const QStringList& fields)
    : impl(new InserterPrivate(Query::contextOf(q), fields))
{ }

Inserter::~Inserter()
{ }

Inserter::Inserter(Inserter &&) = default;

InserterPerformer Inserter::values(const QVariantList& data) &&
{
    return InserterPerformer(std::move(*this)).values(data);
}

/***************************************************************************************/

InserterPerformer::~InserterPerformer()
{ }

InserterPerformer::InserterPerformer(Inserter&& inserter)
    : impl(std::move(inserter.impl))
{ }

InserterPerformer InserterPerformer::values(const QVariantList& data) &&
{
    impl->m_data.append(data);
    return std::move(*this);
}

QList<int> InserterPerformer::perform() &&
{
    QList<int> result;

    QStringList valueTail;
    for(const QVariantList& dataTuple : impl->m_data)
    {
        QStringList vBlock;
        for(const QVariant& value : dataTuple)
            vBlock << OP::Clause::escapeValue(value);

        valueTail << QString("(%1)").arg(vBlock.join(','));
    }

    const QString sql = Inserter::INSERT_SQL
                    .arg(impl->m_context->m_tableName)
                    .arg(QString("(%1)").arg(impl->m_fields.join(',')))
                    .arg(valueTail.join(','))
                    .arg(impl->m_context->m_pkey);

    QSqlQuery q = impl->m_context->performSQL(sql);
    while(q.next())
        result.append(q.value(0).toInt());

    return result;
}
