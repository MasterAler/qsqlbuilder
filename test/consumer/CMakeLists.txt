cmake_minimum_required(VERSION 3.16)
project(QSqlBuilderConsumer LANGUAGES CXX)

# How the consumer obtains the QSqlBuilder::QSqlBuilder target (issue #17):
#   source    the repository checkout, added with add_subdirectory (default)
#   installed find_package against an installed, relocatable CMake package;
#             point CMAKE_PREFIX_PATH or QSqlBuilder_DIR at the install tree
#   fetch     FetchContent from a source archive; requires
#             -DQSQLBUILDER_SOURCE_URL=<archive> and
#             -DQSQLBUILDER_SOURCE_HASH=<sha256 of the archive>
set(QSQLBUILDER_CONSUMER_MODE "source" CACHE STRING
    "How to consume QSqlBuilder: source, installed or fetch")
set_property(CACHE QSQLBUILDER_CONSUMER_MODE PROPERTY STRINGS source installed fetch)

# Capture what the caller explicitly opted into BEFORE the library defines its
# own options: a test target appearing without such opt-in is a leak, whatever
# mode supplied the library and whatever the defaults happen to do.
set(_qsqlbuilder_test_opt_in FALSE)
if(DEFINED QSQLBUILDER_BUILD_TESTS AND QSQLBUILDER_BUILD_TESTS)
    set(_qsqlbuilder_test_opt_in TRUE)
endif()
set(_qsqlbuilder_integration_opt_in FALSE)
if(DEFINED QSQLBUILDER_BUILD_INTEGRATION_TESTS AND QSQLBUILDER_BUILD_INTEGRATION_TESTS)
    set(_qsqlbuilder_integration_opt_in TRUE)
endif()

# The library's test options are deliberately left to their embedded defaults
# here (unit tests OFF unless opted in), so these builds exercise them; callers
# that want the suites pass -DQSQLBUILDER_BUILD_TESTS=ON themselves.

if(QSQLBUILDER_CONSUMER_MODE STREQUAL "source")
    set(library_source "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    add_subdirectory("${library_source}" qsqlbuilder)
elseif(QSQLBUILDER_CONSUMER_MODE STREQUAL "installed")
    find_package(QSqlBuilder REQUIRED CONFIG)
elseif(QSQLBUILDER_CONSUMER_MODE STREQUAL "fetch")
    include(FetchContent)
    if(NOT QSQLBUILDER_SOURCE_URL OR NOT QSQLBUILDER_SOURCE_HASH)
        message(FATAL_ERROR
            "fetch mode needs -DQSQLBUILDER_SOURCE_URL=<source archive> "
            "-DQSQLBUILDER_SOURCE_HASH=<sha256 of the archive>")
    endif()
    # Unpacked archives get fresh timestamps (CMP0135, CMake >= 3.24).
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    # Normalize a local Windows path so its backslashes cannot become invalid
    # escapes in the generated download script. URLs keep their separators:
    # TO_CMAKE_PATH would split one at the ':' between scheme and host.
    set(qsqlbuilder_source_url "${QSQLBUILDER_SOURCE_URL}")
    if(NOT qsqlbuilder_source_url MATCHES "^[A-Za-z][A-Za-z0-9+.-]*://")
        file(TO_CMAKE_PATH "${qsqlbuilder_source_url}" qsqlbuilder_source_url)
    endif()
    FetchContent_Declare(qsqlbuilder
        URL "${qsqlbuilder_source_url}"
        URL_HASH SHA256=${QSQLBUILDER_SOURCE_HASH})
    FetchContent_MakeAvailable(qsqlbuilder)
else()
    message(FATAL_ERROR "Unknown QSQLBUILDER_CONSUMER_MODE '${QSQLBUILDER_CONSUMER_MODE}'")
endif()

# An embedded library must not drag its tests or the Qt Test dependency into
# the consumer unless the caller opted in, whatever mode supplied it.
if((NOT _qsqlbuilder_test_opt_in AND TARGET tst_sqlbuilder_unit)
   OR (NOT _qsqlbuilder_integration_opt_in AND TARGET tst_sqlbuilder_integration))
    message(FATAL_ERROR "QSqlBuilder test targets leaked into the consumer build without opt-in")
endif()

add_executable(qsqlbuilder_consumer main.cpp)
target_link_libraries(qsqlbuilder_consumer PRIVATE QSqlBuilder::QSqlBuilder)

# The directory holding the public <QSqlBuilder/*.h> headers, from wherever the
# target came from: the checkout, the FetchContent source tree or the install.
if(QSQLBUILDER_CONSUMER_MODE STREQUAL "source")
    set(qsqlbuilder_public_include_dir "${library_source}/include")
elseif(QSQLBUILDER_CONSUMER_MODE STREQUAL "fetch")
    set(qsqlbuilder_public_include_dir "${qsqlbuilder_SOURCE_DIR}/include")
else()
    get_target_property(qsqlbuilder_iface_includes QSqlBuilder::QSqlBuilder
        INTERFACE_INCLUDE_DIRECTORIES)
    set(qsqlbuilder_public_include_dir "")
    foreach(candidate IN LISTS qsqlbuilder_iface_includes)
        if(NOT candidate MATCHES "[<]" AND IS_DIRECTORY "${candidate}/QSqlBuilder")
            set(qsqlbuilder_public_include_dir "${candidate}")
        endif()
    endforeach()
endif()
if(NOT IS_DIRECTORY "${qsqlbuilder_public_include_dir}/QSqlBuilder")
    message(FATAL_ERROR
        "Cannot locate the public headers of the '${QSQLBUILDER_CONSUMER_MODE}' build")
endif()

# Compile each public header as the first include in its own translation unit.
file(GLOB public_headers CONFIGURE_DEPENDS
    RELATIVE "${qsqlbuilder_public_include_dir}"
    "${qsqlbuilder_public_include_dir}/QSqlBuilder/*.h")
foreach(header IN LISTS public_headers)
    get_filename_component(name "${header}" NAME_WE)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/${name}_include.cpp")
    file(GENERATE OUTPUT "${source}" CONTENT "#include <${header}>\n")
    target_sources(qsqlbuilder_consumer PRIVATE "${source}")
endforeach()

enable_testing()
add_test(NAME consumer COMMAND qsqlbuilder_consumer)
