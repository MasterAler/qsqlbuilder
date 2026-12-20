#include "Where.h"
#include "Query.h"

#include <QDateTime>

namespace OP
{

Clause Clause::operator!() &&
{
    m_sql = QString("NOT (%1)").arg(m_sql);
    return std::move(*this);
}

Clause Clause::operator&&(Clause&& other) &&
{
    m_sql = QString("(%1) AND (%2)").arg(m_sql, other.m_sql);
    return std::move(*this);
}

Clause Clause::operator||(Clause&& other) &&
{
    m_sql = QString("(%1) OR (%2)").arg(m_sql, other.m_sql);
    return std::move(*this);
}

QString Clause::getSQl() &&
{
    return std::move(m_sql);
}

QString Clause::escapeValue(const QVariant& value)
{
    /* Honestly taken from QSqlDriver class */
    const QString NULL_STR = "NULL";

    if (value.isNull())
        return NULL_STR;

    QString result;

    // QVariant::isNull() used to delegate to the wrapped type's isNull()
    // (null QString, invalid QDate, ...) until Qt 6; the explicit checks
    // below keep identical SQL on Qt 5 and Qt 6.

    // userType() + QMetaType:: labels instead of the removed-in-Qt6
    // QVariant::type() / QVariant::Type: same numeric values on Qt 5 and 6.
    switch(value.userType())
    {
    case QMetaType::Int:
    case QMetaType::UInt:
        result = value.toString();
        break;

    case QMetaType::QDate:
        if (!value.toDate().isValid())
            return NULL_STR;
        result = value.toDate().toString(Qt::ISODate);
        break;
    case QMetaType::QTime:
        if (!value.toTime().isValid())
            return NULL_STR;
        result = value.toTime().toString(Qt::ISODate);
        break;
    case QMetaType::QDateTime:
        if (!value.toDateTime().isValid())
            return NULL_STR;
        result = value.toDateTime().toString(Qt::ISODate);
        break;

    case QMetaType::QChar:
        if (value.toChar().isNull())
            return NULL_STR;
        result = value.toString().trimmed().replace('\'', "''");
        break;
    case QMetaType::QString:
        if (value.toString().isNull())
            return NULL_STR;
        result = value.toString().trimmed().replace('\'', "''");
        break;

    case QMetaType::Bool:
        result = QString::number(value.toBool());
        break;

    case QMetaType::QByteArray:
    {
        if (value.toByteArray().isNull())
            return NULL_STR;

        static const char hexchars[] = "0123456789abcdef";
        QString res;
        QByteArray ba = value.toByteArray();
        for (int i = 0; i < ba.size(); ++i)
        {
            uchar s = static_cast<uchar>(ba[i]);
            res += QLatin1Char(hexchars[s >> 4]);
            res += QLatin1Char(hexchars[s & 0x0f]);
        }
        result = res;
        break;
    }

    default:
        result = value.toString();
    }

    return QString("'%1'").arg(result);
}

Clause EQ(const QString& fieldName, const QVariant& value)
{
    return Clause{fieldName, "=", Clause::escapeValue(value.toString())};
}

Clause NEQ(const QString& fieldName, const QVariant& value)
{
    return Clause{fieldName, "!=", Clause::escapeValue(value.toString())};
}

Clause LT(const QString& fieldName, const QVariant& value)
{
    return Clause{fieldName, "<", Clause::escapeValue(value.toString())};
}

Clause GT(const QString& fieldName, const QVariant& value)
{
    return Clause{fieldName, ">", Clause::escapeValue(value.toString())};
}

Clause LE(const QString& fieldName, const QVariant& value)
{
    return Clause{fieldName, "<=", Clause::escapeValue(value.toString())};
}

Clause GE(const QString& fieldName, const QVariant& value)
{
    return Clause{fieldName, ">=", Clause::escapeValue(value.toString())};
}

Clause IN(const QString& fieldName, const QVariantList& values)
{
    QStringList stringValues;
    for (const QVariant& value : values)
        stringValues << Clause::escapeValue(value);

    return Clause{fieldName, "IN", QString("(%1)").arg(stringValues.join(','))};
}

Clause IS_NULL(const QString& fieldName)
{
    return Clause{fieldName, "IS", Clause::escapeValue(QVariant())};
}

}
