#pragma once

#include <QSqlError>

namespace QSqlBuilder {

/*!
 * \brief The ExecutionResult struct
 * is the outcome of a write, an UPDATE or a DELETE: the number of rows the
 * driver reports as affected, zero included, or the error that stopped the
 * statement, among it the fact that it was not executed at all because its
 * transaction had already failed. A statement that ran and matched no row
 * succeeded; its count is zero, not -1, which means the driver reports none.
 * It keeps neither the Query nor the builder alive.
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
    int rowsAffected;     // -1 unless Success and the driver reports a count; 0 when no row matched

    // Whether the statement ran, whatever the count: a zero-row write is a success
    bool succeeded() const { return status == Status::Success; }
    explicit operator bool() const { return succeeded(); }
};

}
