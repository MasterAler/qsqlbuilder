# vcpkg overlay port for QSqlBuilder (#23). The static library and its relocatable
# CMake package come from the project's own install rules (#17); Qt is vcpkg's qtbase
# with Core and Sql only. This path neither knows about an external Qt SDK (#17, #22)
# nor about Conan, and it requests no SQL driver: QSQLITE ships with qtbase, and an
# application adds the drivers it needs as qtbase features (sql-odbc, sql-psql, ...).

# Pin the commit behind v1.0.0 and the SHA512 of its commit archive.
# See docs/vcpkg.md for the update procedure.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO MasterAler/qsqlbuilder
    REF 335e54a861c8f2f8c22aed2a22e9995f9c2149ef
    SHA512 f5ce5457dd0fc899a3a09296b7e8a2691859076b3d7e5ec067f6753b8b505cfd03b6bcdf381b91551430ef7af8754a42286e34fa55dd8a93e5b6851fac375b72
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DQSQLBUILDER_BUILD_TESTS=OFF
        -DQSQLBUILDER_BUILD_INTEGRATION_TESTS=OFF
)
vcpkg_cmake_install()

# The install rules put the package under lib/cmake/QSqlBuilder; vcpkg collects it in
# share/qsqlbuilder next to the license and merges the debug and release targets.
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/QSqlBuilder)

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
configure_file("${CMAKE_CURRENT_LIST_DIR}/usage" "${CURRENT_PACKAGES_DIR}/share/${PORT}/usage" COPYONLY)

# The debug install repeats the headers, the license and the CMake files already merged.
file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
    "${CURRENT_PACKAGES_DIR}/share/doc")
