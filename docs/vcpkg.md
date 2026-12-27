# vcpkg overlay

The port in [ports/qsqlbuilder](../ports/qsqlbuilder) builds the static QSqlBuilder
library with the project's own CMake install rules and Qt 6 from vcpkg. It works
without Conan and knows nothing about an installed Qt SDK: with an SDK of your own,
use the [installed package or FetchContent](../README.md#using-it-from-your-own-project)
(#17) or [Conan 2](conan.md) (#22). Qt 5 is not covered by this path.

## Requirements

- A vcpkg checkout with `bootstrap-vcpkg` run. The Qt version comes from the
  vcpkg ports tree, so record the commit you verified with; the one tested here
  is listed below.
- CMake 3.16 or newer for the application, as everywhere else.

## The source pin

The overlay builds the commit in `portfile.cmake`, even when you use it from
a different checkout. The copy in the 1.0.0 source tree still builds 0.1.0
(`10abdbf71b2da31218db3d25a71b47969fee5b05`). The release commit and the
SHA512 of its archive are only available once that commit exists.

For the latest overlay, see [ports/qsqlbuilder on master](https://github.com/MasterAler/qsqlbuilder/tree/master/ports/qsqlbuilder).
Check the version in its `vcpkg.json` before using it.

To move the pin to a release tag, replace `REF` with the commit the tag names
(`git rev-parse <tag>^{commit}`) and `SHA512` with the hash of that commit's
archive; vcpkg prints the expected hash when the two disagree:

```sh
curl -L https://github.com/MasterAler/qsqlbuilder/archive/<commit>.tar.gz | sha512sum
```

Keep `REF` a commit rather than the tag name, as vcpkg's own registry requires.
`version` is the CMake project version of the pinned source: follow it when
the upstream version changes and reset `port-version` to 0, or omit it. For a
packaging change at the same upstream version, a new pin within that version
included, increment `port-version` instead. `python test/vcpkg_overlay.py`
checks the installed package against both.

## Use it from a manifest project

Add the overlay to `vcpkg-configuration.json` next to the application's
`vcpkg.json`, with a path relative to that file:

```json
{
  "overlay-ports": ["../qsqlbuilder/ports"]
}
```

Name `qsqlbuilder` among the dependencies, and `qtbase` as well:

```json
{
  "name": "myapp",
  "version": "0.1.0",
  "builtin-baseline": "<your baseline>",
  "dependencies": [
    "qsqlbuilder",
    { "name": "qtbase", "default-features": false, "features": ["sql", "widgets"] }
  ]
}
```

The library needs Qt Core and Sql only, which is what its port requests:
`qtbase` with the `sql` feature and no default features. vcpkg, however, applies
the default features of every port that the top-level manifest does not name, so
`qsqlbuilder` on its own brings the default `qtbase` (GUI, Widgets, Network,
ICU, OpenSSL, the PostgreSQL driver and more) and a build that is several times
longer. Naming `qtbase` yourself keeps Qt to what you use: `sql` for
QSqlBuilder, plus the modules your application needs (`widgets`, `network`,
...), or plain `"qtbase"` if you want them all. The port works with any of
these.

```sh
vcpkg install
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

```cmake
find_package(QSqlBuilder CONFIG REQUIRED)
target_link_libraries(myapp PRIVATE QSqlBuilder::QSqlBuilder)
```

It is the same `QSqlBuilder::QSqlBuilder` target as in #17 and #22. Qt Core and
Sql come through it; nothing else from Qt, and no Qt Test.

Without a manifest, install the port into the vcpkg instance like any other.
Name `qtbase` on the command line for the same reason, with `core` spelled out;
`qtbase[sql]` alone re-engages the default features there too:

```sh
vcpkg install qsqlbuilder:x64-windows "qtbase[core,sql]:x64-windows" --overlay-ports=<qsqlbuilder>/ports
```

## SQL driver plugins

QSqlBuilder requests no SQL driver, and its package contains none. The QSQLITE
driver ships with `qtbase` as soon as `sql` is enabled, with Qt's bundled
SQLite; the other drivers are `qtbase` features for the application to add,
`sql-odbc` for SQL Server through QODBC and `sql-psql` for PostgreSQL.

Qt plugins stay in the Qt plugin directory, `vcpkg_installed/<triplet>/Qt6/plugins`,
and a deployed application finds them only when they travel with it: copy
`sqldrivers/` next to the executable, point `QT_PLUGIN_PATH` at the plugin
directory, or let `windeployqt` (the `windeployqt` feature of `qtbase`) deploy
the plugins of a released application. The first two were verified here. A
test that runs from the build tree takes the second route, because the vcpkg
toolchain puts the Qt DLLs next to the executable but leaves the plugins
where they are:

```cmake
set_tests_properties(mytest PROPERTIES ENVIRONMENT
    "QT_PLUGIN_PATH=${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/Qt6/plugins")
```

## Verify the port

```sh
python test/vcpkg_overlay.py --vcpkg-root <vcpkg> --triplet x64-windows
```

The script needs CMake 3.26 or newer for `ctest --no-tests=error`. It creates
a clean manifest project from [test/consumer](../test/consumer) under
`build/vcpkg-overlay-<id>/`, installs `qsqlbuilder` from the overlay and Qt
from vcpkg into it, and runs the SQLite example against the installed package
through the vcpkg toolchain. On the way it checks that the package carries
the license as `share/qsqlbuilder/copyright` and the usage file, that its
CMake files embed no local path of the build machine, that the headers are
installed once, that the installed package reports the port's version, that
the consumer's configure resolved QSqlBuilder, Qt6, Qt6Core and Qt6Sql
inside the vcpkg install tree rather than in another Qt SDK, and that the
QSQLITE driver is a loadable plugin; the consumer test itself must exist and
pass. Logs and the install tree stay in the printed work directory. The
script uses vcpkg's binary caches as configured, so a second run restores Qt
instead of building it. A network that reaches neither `download.qt.io` nor
the fallback mirror listed by the `qtbase` port can pre-place the verified
source archive in `<vcpkg>/downloads`; vcpkg checks its SHA512 and skips the
download.

The `vcpkg` workflow runs the same script on GitHub Actions when the port,
the script, the consumer example or the workflow changes, and on demand. No
runner image carries a binary cache, so the first run of a cache key builds
Qt and later runs restore it from the vcpkg binary cache kept with
`actions/cache`.

## Tested configuration

| | |
|---|---|
| vcpkg | commit `04a9d8e5212d01ee1dd9478eadd9caade4f8b0d4` (tool 2026-07-27) |
| Qt | `qtbase` 6.11.1 (`port-version` 1) with `concurrent, core, doubleconversion, future, sql`; QSQLITE with Qt's bundled SQLite |
| Other packages | `double-conversion` 3.4.0, `pcre2` 10.47#1, `zlib` 1.3.2#2, `md4c` 0.5.3 |
| Triplet | `x64-windows`: Debug and Release, dynamic CRT, shared Qt |
| System | Windows 11 Pro 26300, MSVC 19.38 from VS 2022 17.8, CMake 3.27.7 with the Visual Studio 17 2022 generator for the consumer and vcpkg's own CMake 4.4.2 with Ninja for the port |
| Source | `qsqlbuilder` 0.1.0 from commit `10abdbf`, archive SHA512 as pinned |

`python test/vcpkg_overlay.py --vcpkg-root C:\vcpkg --triplet x64-windows`
passed with it: every check above and the consumer test. The classic-mode
command was run the same way against a scratch install root.

The consumer passes with `QT_PLUGIN_PATH` set as above and with
`sqldrivers/` copied next to the executable. Without either it fails with
`QSqlDatabase: can not load requested driver 'QSQLITE'`: the toolchain puts
the Qt DLLs next to the executable and leaves the plugins in the Qt tree.

## Not covered

- Qt 5, and static Qt triplets such as `x64-windows-static-md` or `x64-linux`:
  a static Qt links the SQL driver into the application, which must then
  import it with `Q_IMPORT_PLUGIN`; the smoke test refuses such triplets.
- Cross-compilation: the port requests no host Qt, since the library runs no
  Qt tool, and was not verified for it.
- The ODBC and PostgreSQL drivers through vcpkg, and an external Qt SDK: use
  #17 or #22 for the latter.
- The public vcpkg registry: a submission needs a release and the maintainer's
  approval, as the roadmap says.
