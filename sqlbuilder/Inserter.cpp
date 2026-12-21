#include "Inserter.h"
#include "Query.h"
#include "QueryContext.h"
#include "SqlFragment.h"

#include <QSet>
#include <utility>

using namespace QSqlBuilder;
using namespace QSqlBuilderInternal;

struct Inserter::InserterPrivate
{
    QString table;
    QStringList fields;
    QString primaryKey;
    QList<QVariantList> rows;
    std::optional<QString> legacyReturning;
    std::optional<QStringList> returning;
};

Inserter::Inserter(const Query* q, const QStringList& fields)
    : m_context(Query::contextOf(q))
    , impl(new InserterPrivate{q->m_tableName, fields, q->m_primaryKey, {}})
{ }

Inserter::Inserter(const QString& table, const QStringList& fields, const QString& returning)
    : Inserter(table, fields)
{
    impl->legacyReturning = returning;
}

Inserter::Inserter(const QString& table, const QStringList& fields)
    : impl(new InserterPrivate{table, fields, {}, {}})
{ }

Inserter::~Inserter() = default;
Inserter::Inserter(Inserter&&) = default;
Inserter& Inserter::operator=(Inserter&&) = default;

InserterPerformer Inserter::values(const QVariantList& data) &&
{
    return InserterPerformer(std::move(*this)).values(data);
}

InserterPerformer::InserterPerformer(Inserter&& inserter)
    : m_context(std::move(inserter.m_context))
    , impl(std::move(inserter.impl))
{ }

InserterPerformer::~InserterPerformer() = default;
InserterPerformer::InserterPerformer(InserterPerformer&&) = default;
InserterPerformer& InserterPerformer::operator=(InserterPerformer&&) = default;

InserterPerformer InserterPerformer::values(const QVariantList& data) &&
{
    impl->rows.append(data);
    return std::move(*this);
}

InserterPerformer InserterPerformer::returning(QStringList columns) &&
{
    impl->returning = std::move(columns);
    return std::move(*this);
}

CompilationResult InserterPerformer::build() const
{
    if (!m_context)
        return build(Dialect::PostgreSQL);
    const auto traits = impl->returning ? m_context->versionedDialectTraits() : m_context->dialectTraits();
    return compile(traits, impl->legacyReturning);
}

CompilationResult InserterPerformer::build(Dialect dialect) const
{
    return compile(DialectTraits::standalone(dialect), impl->legacyReturning);
}

CompilationResult InserterPerformer::compile(const DialectTraits& traits,
                                             const std::optional<QString>& legacyReturning) const
{
    if (impl->table.trimmed().isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("INSERT requires a target table")};
    if (impl->fields.isEmpty() || impl->rows.isEmpty())
        return QSqlBuilder::CompileError{QStringLiteral("INSERT requires fields and at least one row of values")};
    if (traits.maxInsertRows && impl->rows.size() > traits.maxInsertRows)
        return QSqlBuilder::CompileError{QStringLiteral(
            "The INSERT lists %1 rows, and this database takes at most %2 in one VALUES clause; "
            "split it into several statements").arg(impl->rows.size()).arg(traits.maxInsertRows)};

    for (const auto& row : impl->rows)
    {
        if (row.size() != impl->fields.size())
            return QSqlBuilder::CompileError{QStringLiteral("INSERT row size must match the field count")};
    }

    SqlFragment resultColumns;
    const bool returnsRows = impl->returning || legacyReturning;
    if (returnsRows)
    {
        if (traits.insertResult == InsertResultSyntax::Unsupported)
            return CompileError{QStringLiteral("INSERT returning columns is unavailable on this database version: "
                                               "SQLite needs 3.35 or later for RETURNING")};

        if (impl->returning)
        {
            if (impl->returning->isEmpty())
                return CompileError{QStringLiteral("returning() requires at least one column")};

            QSet<QString> seen;
            for (const QString& name : *impl->returning)
            {
                if (seen.contains(name))
                    return CompileError{QStringLiteral("Duplicate INSERT result column: %1").arg(name)};
                if (!seen.isEmpty())
                    resultColumns.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
                if (traits.insertResult == InsertResultSyntax::OutputInserted)
                    resultColumns.append(SqlFragment::trustedSyntax(QStringLiteral("INSERTED.")));
                resultColumns.append(ReferenceRenderer::identifier({name}, traits.strictQuotes));
                seen.insert(name);
            }
        }
        else
        {
            if (legacyReturning->trimmed().isEmpty())
                return CompileError{QStringLiteral("Legacy INSERT requires a RETURNING expression or a discoverable primary key")};

            if (traits.insertResult == InsertResultSyntax::OutputInserted)
            {
                // OUTPUT reaches the stored columns through the INSERTED prefix
                // only: the legacy key is a column name here, not an expression.
                resultColumns = SqlFragment::trustedSyntax(QStringLiteral("INSERTED."))
                    .append(ReferenceRenderer::identifier({*legacyReturning}, traits.strictQuotes));
            }
            else
            {
                resultColumns = SqlFragment::trustedSyntax(*legacyReturning);
            }
        }
    }

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("INSERT INTO %1 (%2)")
                                              .arg(impl->table, impl->fields.join(QStringLiteral(", "))));
    if (returnsRows && traits.insertResult == InsertResultSyntax::OutputInserted)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" OUTPUT "))).append(resultColumns);
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(" VALUES ")));
    for (auto row = impl->rows.cbegin(); row != impl->rows.cend(); ++row)
    {
        if (row != impl->rows.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));

        sql.append(SqlFragment::trustedSyntax(QStringLiteral("(")));
        for (auto value = row->cbegin(); value != row->cend(); ++value)
        {
            if (value != row->cbegin())
                sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));
            sql.append(SqlFragment::value(*value));
        }
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    }

    if (returnsRows && traits.insertResult == InsertResultSyntax::Returning)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" RETURNING "))).append(std::move(resultColumns));
    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
}

InsertResult InserterPerformer::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.performCompiled(build());
    InsertResult result{{executed.status, executed.error, executed.rowsAffected}, {}, std::nullopt};
    if (impl->returning)
    {
        result.rows.reserve(executed.rows.size());
        for (const auto& values : executed.rows)
        {
            QVariantMap row;
            for (int i = 0; i < impl->returning->size(); ++i)
                row.insert(impl->returning->at(i), values.at(i));
            result.rows.append(std::move(row));
        }

        // Every returned row stands for one inserted row, so a count that
        // disagrees with them is no count: QODBC reports 0 or -1 for INSERT ... OUTPUT.
        if (result.rowsAffected != result.rows.size())
            result.rowsAffected = -1;
    }

    return result;
}

QList<int> InserterPerformer::perform() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto traits = context.versionedDialectTraits();
    QString returning = impl->primaryKey;
    if (!impl->returning && returning.isEmpty() && traits.insertResult != InsertResultSyntax::Unsupported)
    {
        if (!context.checkConnection())
            return {};

        const QString primaryKey = context.primaryKeyName(impl->table);
        if (!primaryKey.isEmpty())
        {
            if (traits.insertResult == InsertResultSyntax::OutputInserted)
                returning = primaryKey;   // compile() qualifies it with INSERTED.
            else
            {
                // Metadata supplies a single column name, even if it contains dots.
                const auto quoted = ReferenceRenderer::identifier({primaryKey}, traits.strictQuotes).compile();
                if (const auto* key = std::get_if<CompiledQuery>(&quoted))
                    returning = key->sql();
            }
        }
    }

    const auto executed = context.performCompiled(compile(traits, returning));
    QList<int> ids;
    for (const auto& row : executed.rows)
        ids.append(row.first().toInt());

    return ids;
}
