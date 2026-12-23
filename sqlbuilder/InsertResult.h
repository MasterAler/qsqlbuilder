#pragma once

#include "ExecutionResult.h"

#include <QVariantMap>

namespace QSqlBuilder {

/*!
 * \brief The InsertResult struct
 * is the outcome of an INSERT: the number of rows the driver reports as
 * inserted, or -1 when it reports none for a statement that returned columns,
 * and the rows an explicit returning() asked for, each a map from the requested
 * column name to its value. Without returning() a successful INSERT has no
 * rows; it neither asks for nor discovers a key.
 */
struct InsertResult : ExecutionResult
{
    QList<QVariantMap> rows;
};

}
