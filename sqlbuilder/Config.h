#pragma once

#include <QString>

/*!
 * \brief The Config struct
 * is a primitive wrapper for connection params.
 * It could be somehow more sophisticated, with connection
 * managing and all, but it's not the purpose of the library,
 * so several static variables just store params, so that
 * other classes (Query class to be exact) are not garbaged with them.
 * There is no shared connection behind them: every Query created from these
 * params opens and owns a private one. The setters are not synchronized,
 * configure everything before queries are created from several threads.
 * Prefer passing an own QSqlDatabase to Query(db, table) over this global setup.
 */
struct Config
{
    /*!
     * \brief setConnectionParams -- convenience method, sets all connection params at once
     * \param driver              -- Qt driver choosing string, like "QPSQL"
     * \param hostname            -- obviously, hostname
     * \param dbname              -- obviously, database name
     * \param username            -- obviously, db user name
     * \param password            -- obviously, db user password
     */
    static void setConnectionParams(const QString& driver, const QString& hostname, const QString& dbname
                                    , const QString& username, const QString& password)
    {
        Config::DRIVER   = driver;
        Config::DBNAME   = dbname;
        Config::HOSTNAME = hostname;
        Config::USERNAME = username;
        Config::PASSWORD = password;
    }

    /*!
     * \brief setConnectionPort -- optional TCP port of the database server.
     * Applied every time a Config-based Query opens its private connection.
     * 0 (the default) keeps the driver default port;
     * out-of-range values are treated as the default.
     */
    static void setConnectionPort(int port)
    {
        Config::PORT = (port > 0 && port < 65536) ? port : 0;
    }

    static QString DRIVER;
    static QString DBNAME;
    static QString HOSTNAME;
    static QString USERNAME;
    static QString PASSWORD;
    static int PORT;
};
