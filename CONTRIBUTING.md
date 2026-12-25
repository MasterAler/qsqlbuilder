# Contributing to QSqlBuilder

Had to write the same bit of SQL by hand for the tenth time? [Open an issue](https://github.com/MasterAler/qsqlbuilder/issues/new) and show me the query and the C++ you'd like to write instead. A real example helps a lot, even if you have no intention of writing the patch yourself. I can even be persuaded to support another database engine or an older/newer version of an existing one. Just don't expect me to support every database under the sun. :)

## Found a bug?

A few lines of C++ and what you expected to happen are a great start. Please mention your Qt version, SQL driver and database version. If the generated SQL looks odd, include the output of `build()` with dummy data. Leave out passwords and private data.

## Got a patch?

Small fixes, tests and clearer examples are welcome. For a bigger API change, let's talk it over in an issue first. I'd like to keep everyday CRUD simple enough to use without declaring your entire database in C++.

Keep the PR focused and tell me what you tested. For a bug fix, a test that fails before the fix is especially handy. If you change how a query is built, check both the SQL and the order of the bound values.

You can run the [default tests](README.md#building) with SQLite. No database server needed. If you do run the [server tests](README.md#tests), please use a dedicated disposable database.
