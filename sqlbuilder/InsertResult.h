#pragma once

#include "ExecutionResult.h"

#include <QVariant>
#include <optional>

namespace QSqlBuilder {

struct InsertResult : ExecutionResult
{
    QList<QVariantMap> rows;
    // Set only when the driver can attribute the ID to this statement.
    std::optional<QVariant> generatedId;
};

}
