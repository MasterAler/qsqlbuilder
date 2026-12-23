#pragma once

#include "ExecutionResult.h"

#include <QSqlError>
#include <QVariantMap>
#include <utility>

namespace QSqlBuilder {

/*!
 * \brief The SelectResult struct
 * is the outcome of a SELECT: its rows, each a map from the result column name
 * (the alias, or the column's own name) to the value, or the error that stopped
 * the statement. A SELECT that matches nothing succeeds with no rows, LIMIT 1
 * included: the rows are a collection whatever the LIMIT, and only a failed
 * statement has an error. The names are unique, or the statement fails. It
 * keeps neither the Query nor the builder alive.
 */
struct SelectResult
{
    using Status = ExecutionResult::Status;

    SelectResult(Status operationStatus, const QSqlError& operationError, QList<QVariantMap> selectedRows)
        : status(operationStatus), error(operationError), rows(std::move(selectedRows))
    { }

    Status status;
    QSqlError error;          // valid unless Success
    QList<QVariantMap> rows;  // empty unless Success

    bool succeeded() const { return status == Status::Success; }
    explicit operator bool() const { return succeeded(); }
};

}
