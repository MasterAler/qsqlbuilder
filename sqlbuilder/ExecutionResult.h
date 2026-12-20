#pragma once

#include <QSqlError>

namespace QSqlBuilder {

/*!
 * \brief The ExecutionResult struct
 * is the outcome of one UPDATE or DELETE: the number of rows the driver
 * reports as affected, zero included, the error that stopped the statement,
 * or the fact that it was not executed at all because its transaction had
 * already failed. It keeps neither the Query nor the builder alive.
 */
struct ExecutionResult
{
    enum class Status
    {
        Success,
        CompileError,
        ConnectionError,
        PrepareError,
        ExecError,
        TransactionFailed   // not sent: an earlier operation failed the transaction; error names its cause
    };

    ExecutionResult(Status operationStatus, const QSqlError& operationError, int affectedRows)
        : status(operationStatus), error(operationError), rowsAffected(affectedRows)
    { }

    Status status;
    QSqlError error;      // valid unless Success
    int rowsAffected;     // -1 unless Success and the driver reports a count

    bool succeeded() const { return status == Status::Success; }
    explicit operator bool() const { return succeeded(); }
};

}
