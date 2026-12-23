#pragma once

#include <QSqlError>

namespace QSqlBuilder {

/*! \brief How Query::transact() ended */
enum class TransactionStatus
{
    Committed,      // COMMIT succeeded
    RolledBack,     // an operation failed and ROLLBACK succeeded; error says which operation
    BeginFailed,    // nothing ran: unusable connection, failed BEGIN, or a nested call, which is refused
    CommitFailed,   // COMMIT failed (error); ROLLBACK was attempted, rollbackError is set if it failed too
    RollbackFailed  // an operation failed (error) and ROLLBACK failed as well (rollbackError): the connection
                    // may still be in a transaction, or the engine had ended it already (SQLite does for some errors)
};

/*!
 * \brief The TransactionResult struct
 * is the outcome of Query::transact(). error is the first operation that
 * failed on the connection, not the last error recorded there. Once that
 * happened, no further operation was sent to the driver. The conversion to
 * bool is explicit: `if (result)` and committed() both read "the transaction
 * was committed", nothing else.
 */
struct TransactionResult
{
    TransactionResult(TransactionStatus outcome, const QSqlError& failure, const QSqlError& rollbackFailure)
        : status(outcome), error(failure), rollbackError(rollbackFailure)
    { }

    TransactionStatus status;
    QSqlError error;         // valid unless Committed
    QSqlError rollbackError; // valid when a ROLLBACK was attempted and could not be done

    bool committed() const { return status == TransactionStatus::Committed; }
    explicit operator bool() const { return committed(); }
};

}
