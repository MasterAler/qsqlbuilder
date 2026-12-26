# Conan 2

The recipe uses Conan 2.34 or newer. It builds the static QSqlBuilder library
with the project's CMake install rules. Its Conan version comes from
`CMakeLists.txt`.

## Use an existing Qt SDK

Put the Qt selection in a host profile and use that profile to create the
package and install the application's dependencies. For example, on Windows
with an installed Qt 6.7.2 MSVC x64 SDK, save this as `qt-external`:

```ini
{% set sdk = "C:/Qt/6.7.2/msvc2019_64" %}
{% set qt_dir = sdk + "/lib/cmake/Qt6" %}

[settings]
os=Windows
arch=x86_64
compiler=msvc
compiler.version=193
compiler.cppstd=17
compiler.runtime=dynamic
compiler.runtime_type=Release
build_type=Release

[options]
qsqlbuilder/*:qt_version=6.7.2
qsqlbuilder/*:qt_linkage=shared

[conf]
tools.cmake.cmaketoolchain:extra_variables*={"QSQLBUILDER_QT_SDK_DIR": "{{ qt_dir }}", "Qt6_DIR": "{{ qt_dir }}"}

[runenv]
PATH=+(path){{ sdk }}/bin
QT_PLUGIN_PATH={{ sdk }}/plugins
```

`QSQLBUILDER_QT_SDK_DIR` identifies the directory containing `Qt6Config.cmake`.
`Qt6_DIR` lets the application find the same Qt directly if it loads Qt
before QSqlBuilder. For Qt 5.15 use the corresponding SDK, exact patch version,
and `Qt5_DIR`. On Linux distributions the config can be under a multiarch
directory, for example `/usr/lib/x86_64-linux-gnu/cmake/Qt6`. The external
SDK must have the Core and Sql CMake configs next to the top-level Qt config
directory. Set the runtime library and plugin paths in `[runenv]` if the
SDK needs them. For the SQLite smoke test the shared QSQLITE driver goes in
the `sqldrivers` subdirectory of the Qt plugin directory.

```sh
conan profile detect
conan create . -pr:h ./qt-external -pr:b default --no-remote --build=missing
```

In the application use a `conanfile.txt` with the version defined by this
checkout:

```ini
[requires]
qsqlbuilder/0.1.0

[generators]
CMakeDeps
CMakeToolchain
VirtualRunEnv
```

```sh
conan install . -of build/conan -pr:h ./qt-external -pr:b default --no-remote --build=never
cmake -S . -B build/app -DCMAKE_TOOLCHAIN_FILE=build/conan/conan_toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/app --config Release
```

```cmake
find_package(QSqlBuilder CONFIG REQUIRED)
target_link_libraries(myapp PRIVATE QSqlBuilder::QSqlBuilder)
```

Activate the generated `conanrun` environment for the application. Qt Core
and Sql come through the exported QSqlBuilder target in both provider modes.

The Conan settings, provider, exact Qt version and Qt linkage identify a
binary. The SDK location stays in the profile, so moving the same SDK only
requires updating the profile. For a custom or vendor build, set
`qsqlbuilder/*:qt_abi_tag` to an identifier for that ABI. Use a distinct tag
if patches, build flags, the compiler runtime, sysroot or static dependencies
change its compatibility at the same Qt version and linkage. The tag is
caller-supplied. CMake verifies the exact version, linkage and ownership of
the selected Core and Sql targets, and the recipe checks that the SDK links
with the host toolchain when building the package. These checks cover
observable mismatches. Custom SDK ABI equivalence is the caller's responsibility.

## Use Conan-managed Qt

Use the same application CMake code and enable the managed provider in the
host profile. This example uses a shared Qt 6.8.3 SDK with SQLite on Ubuntu
24.04 with GCC 13:

```ini
[settings]
os=Linux
arch=x86_64
compiler=gcc
compiler.version=13
compiler.cppstd=gnu17
compiler.libcxx=libstdc++11
build_type=Release

[options]
qsqlbuilder/*:qt_provider=conan
qsqlbuilder/*:qt_version=6.8.3
qsqlbuilder/*:qt_linkage=shared
qt/*:shared=True
qt/*:with_sqlite3=True
```

The application uses the generated Qt config from `CMakeDeps` in the same
generators directory as `conan_toolchain.cmake`. The published Linux Qt
binary for this profile uses shared dependencies. Pin their version ranges
for this smoke configuration and let Conan build any missing binaries:

```sh
conan lock add --requires=harfbuzz/15.0.0 --requires=sqlite3/3.54.0 \
  --requires=zlib/1.3.2 --lockfile-out=qt-managed.lock
conan create . -pr:h ./qt-managed -pr:b ./qt-managed -o:h '*:shared=True' \
  --lockfile=qt-managed.lock --lockfile-partial --build=missing
```

The Qt recipe checks the system development libraries for this build,
including Xorg. Its runtime environment supplies the plugin path for
`test_package`. To run the application, activate its generated
`conanrun` environment.
Static Qt packages may require the application to link and import the desired
static SQL driver. The smoke configuration here uses a shared SQLite plugin.

The managed smoke test passed on Ubuntu 24.04 with Conan 2.34.0, CMake 3.28.3
and GCC 13.3. The host graph contained one Qt package, Qt 6.8.3, and the
consumer opened an in-memory SQLite database through its QSQLITE plugin.

An application that loads managed Qt first must load it from the selected
Conan generators directory. QSqlBuilder checks the loaded config and reuses
its Core and Sql targets. Run `python test/conan_managed_preload.py` to check
that selection offline with CMakeDeps fixtures.

## Check SDK switching and relocation

Create external host profiles for Qt 5.15 and Qt 6 with the same compiler,
architecture and build type. Copy the Qt 5 SDK to a second directory and make
a profile with its new config, bin and plugin paths. Keep the Qt version,
linkage and ABI tag from the first profile.

```sh
python test/conan_cache.py ./qt5 ./qt6 ./qt5-relocated --build-profile ./build-profile
```

The test uses one fresh Conan cache. It checks that Qt 6 needs its own
package, that returning to Qt 5 and using the relocated copy both reuse the
first binary, and that changing an ABI tag selects a different package.
It also checks that a missing SDK, an incorrect Qt version, and a shared SDK
declared as static are rejected. Logs and JSON graphs are saved in the printed
build directory.

The external cache test passed with Conan 2.34.0, CMake 3.27.7 and MSVC
19.38 x64 Release using Qt 5.15.2 and Qt 6.7.2. The relocated Qt 5 SDK reused
both the package ID and package revision. A separate x86 build rejected
the x64 SDK, and changing the MSVC runtime selected a different package ID.
In a CMake consumer, loading the selected Qt before QSqlBuilder succeeded,
and loading the copy of the same version while the profile selected the
original SDK was rejected.
