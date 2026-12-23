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
    // A quoted table reference; its fields are checked at build like UPDATE's
    TableRef target;
    // The names given, as bare references; the references the caller gave, as they are
    QList<ColumnRef> fields;
    QList<QVariantList> rows;
    std::optional<QList<ColumnRef>> returning;
};

namespace
{
QList<ColumnRef> bareReferences(const QStringList& names)
{
    QList<ColumnRef> fields;
    for (const QString& name : names)
        fields.append(ColumnRef(name));
    return fields;
}
}

Inserter::Inserter(const Query* q, const QStringList& fields)
    : Inserter(Query::contextOf(q), QSqlBuilder::TableRef(q->m_tableName), fields)
{ }

Inserter::Inserter(const QString& table, const QStringList& fields)
    : Inserter(nullptr, QSqlBuilder::TableRef(table), fields)
{ }

Inserter::Inserter(std::shared_ptr<QueryContext> context, TableRef table, const QStringList& fields)
    : Inserter(std::move(context), std::move(table), bareReferences(fields))
{ }

Inserter::Inserter(std::shared_ptr<QueryContext> context, TableRef table, QList<ColumnRef> fields)
    : m_context(std::move(context))
    , impl(new InserterPrivate{std::move(table), std::move(fields), {}, {}})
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
    return std::move(*this).returningColumns(bareReferences(columns));
}

InserterPerformer InserterPerformer::returningColumns(QList<ColumnRef> columns) &&
{
    impl->returning = std::move(columns);
    return std::move(*this);
}

InserterPerformer InserterPerformer::returning(std::initializer_list<ColumnRef> columns) &&
{
    return std::move(*this).returningColumns(QList<ColumnRef>(columns));
}

CompilationResult InserterPerformer::build() const
{
    if (!m_context)
        return build(Dialect::PostgreSQL);
    const auto traits = impl->returning ? m_context->versionedDialectTraits() : m_context->dialectTraits();
    return compile(traits);
}

CompilationResult InserterPerformer::build(Dialect dialect) const
{
    return compile(DialectTraits::standalone(dialect));
}

CompilationResult InserterPerformer::compile(const DialectTraits& traits) const
{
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

    if (const QString problem = ReferenceRenderer::aliasedTargetProblem(impl->target, QStringLiteral("INSERT"));
        !problem.isNull())
        return QSqlBuilder::CompileError{problem};

    SqlFragment resultColumns;
    if (impl->returning)
    {
        if (traits.insertResult == InsertResultSyntax::Unsupported)
            return CompileError{QStringLiteral("INSERT returning columns is unavailable on this database version: "
                                               "SQLite needs 3.35 or later for RETURNING")};

        if (impl->returning->isEmpty())
            return CompileError{QStringLiteral("returning() requires at least one column")};

        QSet<QString> seen;
        for (const ColumnRef& column : *impl->returning)
        {
            if (const QString problem = ReferenceRenderer::foreignColumnProblem(
                    impl->target, column, QStringLiteral("INSERT")); !problem.isNull())
                return QSqlBuilder::CompileError{problem};

            const QString name = ReferenceRenderer::unqualifiedName(column);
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

    auto sql = SqlFragment::trustedSyntax(QStringLiteral("INSERT INTO "));
    sql.append(ReferenceRenderer::table(impl->target, traits.quotes));
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(" (")));
    QStringList names;
    for (auto field = impl->fields.cbegin(); field != impl->fields.cend(); ++field)
    {
        if (field != impl->fields.cbegin())
            sql.append(SqlFragment::trustedSyntax(QStringLiteral(", ")));

        // The target takes its own columns, each named once, by the engine's rule for names
        const QString name = ReferenceRenderer::unqualifiedName(*field);
        if (const QString problem = ReferenceRenderer::foreignColumnProblem(
                impl->target, *field, QStringLiteral("INSERT")); !problem.isNull())
            return QSqlBuilder::CompileError{problem};
        for (const QString& seen : names)
            if (sameIdentifier(seen, name, traits.identifierCase))
                return QSqlBuilder::CompileError{QStringLiteral("Duplicate INSERT column: %1").arg(name)};
        names.append(name);
        sql.append(ReferenceRenderer::identifier({name}, traits.quotes));
    }
    sql.append(SqlFragment::trustedSyntax(QStringLiteral(")")));
    if (impl->returning && traits.insertResult == InsertResultSyntax::OutputInserted)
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

    if (impl->returning && traits.insertResult == InsertResultSyntax::Returning)
        sql.append(SqlFragment::trustedSyntax(QStringLiteral(" RETURNING "))).append(std::move(resultColumns));
    return sql.append(SqlFragment::trustedSyntax(QStringLiteral(";"))).compile(traits);
}

InsertResult InserterPerformer::execute() &&
{
    auto& context = QueryContext::forExecution(m_context.get());
    const auto executed = context.performCompiled(build());
    InsertResult result{{executed.status, executed.error, executed.rowsAffected}, {}};
    if (impl->returning)
    {
        result.rows.reserve(executed.rows.size());
        for (const auto& values : executed.rows)
        {
            QVariantMap row;
            for (int i = 0; i < impl->returning->size(); ++i)
                row.insert(ReferenceRenderer::unqualifiedName(impl->returning->at(i)), values.at(i));
            result.rows.append(std::move(row));
        }

        // Every returned row stands for one inserted row, so a count that
        // disagrees with them is no count: QODBC reports 0 or -1 for INSERT ... OUTPUT.
        if (result.rowsAffected != result.rows.size())
            result.rowsAffected = -1;
    }

    return result;
}
