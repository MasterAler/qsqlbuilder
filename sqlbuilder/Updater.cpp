#include "Updater.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <optional>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Updater::UpdaterPrivate
{
    // The QVariantMap form: a trusted SQL target string
    QString table;
    QVariantMap values;
    // The set() form: a structured target
    std::optional<TableRef> target;
    QList<Assignment> assignments;
    std::optional<OP::Clause> where;
    bool allRows = false;
};

Updater::Updater(const Query* q, const QVariantMap& updateValues)
    : m_context(Query::contextOf(q))
    , impl(new UpdaterPrivate{q->m_tableName, updateValues, {}})
{ }

Updater::Updater(const QString& table, const QVariantMap& updateValues)
    : impl(new UpdaterPrivate{table, updateValues, {}})
{ }

Updater::Updater(TableRef table)
    : impl(new UpdaterPrivate{{}, {}, std::move(table)})
{ }

Updater::Updater(const Query* q, TableRef table)
    : m_context(Query::contextOf(q))
    , impl(new UpdaterPrivate{{}, {}, std::move(table)})
{ }

Updater::~Updater() = default;
Updater::Updater(Updater&&) = default;
Updater& Updater::operator=(Updater&&) = default;

Updater Updater::set(const QString& column, const QVariant& value) &&
{
    return std::move(*this).set(ColumnRef(column), value);
}

void Updater::assign(ColumnRef column, QVariant value)
{
    impl->assignments.append(Assignment{std::move(column), std::move(value)});
}

Updater Updater::where(OP::Clause&& clause) &&
{
    impl->where = std::move(clause);
    return std::move(*this);
}

Updater Updater::allRows() &&
{
    impl->allRows = true;
    return std::move(*this);
}

QSqlBuilder::CompilationResult Updater::build() const
{
    return build(m_context ? m_context->dialectTraits() : DialectTraits::standalone(Dialect::PostgreSQL));
}

QSqlBuilder::CompilationResult Updater::build(Dialect dialect) const
{
    return build(DialectTraits::standalone(dialect));
}

QSqlBuilder::CompilationResult Updater::build(const DialectTraits& traits) const
{
    auto sql = SqlFragment::trustedSyntax(QStringLiteral("UPDATE "));

    if (!impl->target)
    {
        if (impl->table.trimmed().isEmpty())
            return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires a target table")};
        if (!impl->assignments.isEmpty())
            return QSqlBuilder::CompileError{
                QStringLiteral("set() needs a table reference: update(table) or Updater(TableRef)")};
        if (impl->values.isEmpty())
            return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires at least one SET value")};
        if (!impl->where && !impl->allRows)
            return QSqlBuilder::CompileError{QStringLiteral(
                "UPDATE without where() targets every row; allRows() allows that")};

        sql.append(SqlFragment::trustedSyntax(impl->table));
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" SET ")));
        for (auto value = impl->values.cbegin(); value != impl->values.cend(); ++value)
        {
            if (value != impl->values.cbegin())
                sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
            sql.append(ReferenceRenderer::identifier({value.key()}, traits.quotes));
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" = ")));
            sql.append(SqlFragment::value(value.value()));
        }
    }
    else
    {
        const auto& target = *impl->target;
        if (const QString problem = ReferenceRenderer::aliasedTargetProblem(target, QStringLiteral("UPDATE"));
            !problem.isNull())
            return QSqlBuilder::CompileError{problem};
        if (impl->assignments.isEmpty())
            return QSqlBuilder::CompileError{QStringLiteral("UPDATE requires at least one set()")};

        sql.append(ReferenceRenderer::table(target, traits.quotes));
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" SET ")));
        QStringList names;
        for (auto assignment = impl->assignments.cbegin(); assignment != impl->assignments.cend(); ++assignment)
        {
            if (const QString problem = ReferenceRenderer::foreignColumnProblem(
                    target, assignment->column, QStringLiteral("UPDATE")); !problem.isNull())
                return QSqlBuilder::CompileError{problem};

            // One column assigned twice: SQLite would take the last value in silence, the
            // others refuse the SQL. Which names are the same column is the dialect's call.
            const QString name = ReferenceRenderer::unqualifiedName(assignment->column);
            for (const QString& seen : names)
                if (sameIdentifier(seen, name, traits.identifierCase))
                    return QSqlBuilder::CompileError{QStringLiteral("Duplicate SET column: %1").arg(name)};
            names.append(name);

            if (assignment != impl->assignments.cbegin())
                sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
            sql.append(ReferenceRenderer::identifier({name}, traits.quotes));
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(" = ")));
            sql.append(SqlFragment::value(assignment->value));
        }

        if (!impl->where && !impl->allRows)
            return QSqlBuilder::CompileError{QStringLiteral(
                "UPDATE without where() targets every row; allRows() allows that")};
    }

    if (impl->where)
    {
        if (impl->where->hasAggregate())
            return QSqlBuilder::CompileError{QStringLiteral(
                "An aggregate function belongs in having(): an UPDATE takes none in its WHERE")};
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" WHERE "))).append(impl->where->render(traits.strictQuotes));
    }

    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
}

bool Updater::perform() &&
{
    return std::move(*this).execute().rowsAffected > 0;
}

QSqlBuilder::ExecutionResult Updater::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.performCompiled(build());
    return {executed.status, executed.error, executed.rowsAffected};
}
