cmake_minimum_required(VERSION 3.16)
project(QSqlBuilderConsumer LANGUAGES CXX)

set(QSQLBUILDER_BUILD_TESTS OFF CACHE BOOL "Build QSqlBuilder unit tests")
set(QSQLBUILDER_BUILD_INTEGRATION_TESTS OFF CACHE BOOL "Build QSqlBuilder integration tests")
set(library_source "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_subdirectory("${library_source}" qsqlbuilder)

add_executable(qsqlbuilder_consumer main.cpp)
target_link_libraries(qsqlbuilder_consumer PRIVATE QSqlBuilder::QSqlBuilder)

# Compile each public header as the first include in its own translation unit.
file(GLOB public_headers CONFIGURE_DEPENDS
    RELATIVE "${library_source}/include" "${library_source}/include/QSqlBuilder/*.h")
foreach(header IN LISTS public_headers)
    get_filename_component(name "${header}" NAME_WE)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/${name}_include.cpp")
    file(GENERATE OUTPUT "${source}" CONTENT "#include <${header}>\n")
    target_sources(qsqlbuilder_consumer PRIVATE "${source}")
endforeach()

enable_testing()
add_test(NAME consumer COMMAND qsqlbuilder_consumer)
