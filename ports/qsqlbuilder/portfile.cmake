# vcpkg overlay port for QSqlBuilder (#23). The static library and its relocatable
# CMake package come from the project's own install rules (#17); Qt is vcpkg's qtbase
# with Core and Sql only. This path neither knows about an external Qt SDK (#17, #22)
# nor about Conan, and it requests no SQL driver: QSQLITE ships with qtbase, and an
# application adds the drivers it needs as qtbase features (sql-odbc, sql-psql, ...).

# Source pin. Until a release exists, REF is a commit on master. To move the pin to a
# release tag, point REF at the commit the tag names (git rev-parse <tag>^{commit}) and
# SHA512 at the archive of that commit; vcpkg prints the expected hash when they differ:
#   curl -L https://github.com/MasterAler/qsqlbuilder/archive/<REF>.tar.gz | sha512sum
# "version" in vcpkg.json is the CMake project version of the pinned source. Increment
# "port-version" for a packaging change at the same upstream version, a new pin within
# that version included; reset it to 0, or omit it, when the upstream version changes.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO MasterAler/qsqlbuilder
    REF 10abdbf71b2da31218db3d25a71b47969fee5b05
    SHA512 3766647384dd525a5ebbbef8a997beb6e8bfbf113f08f328bbec5907a58667b9d98cbae55ca87010e2ecbe438de4b06a081aaf027a8ef99f6b6912a7b9dd5580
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
