cmake_minimum_required(VERSION 3.25)

project(ferrite
    VERSION 1.0.0
    DESCRIPTION "Low-latency limit order book matching engine"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(FERRITE_BUILD_TESTS      "Build unit tests"                      ${PROJECT_IS_TOP_LEVEL})
option(FERRITE_BUILD_BENCHMARKS "Build benchmarks"                      ${PROJECT_IS_TOP_LEVEL})
option(FERRITE_BUILD_CLI        "Build the ferrite-cli tool"            ${PROJECT_IS_TOP_LEVEL})
option(FERRITE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors"   ON)
option(FERRITE_ENABLE_LTO       "Enable link-time optimisation"         OFF)
set(FERRITE_SANITIZER "" CACHE STRING "Sanitizer: '', address, undefined, address+undefined, thread")

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Sanitizers)

# ------------------------------------------------------------------ library

add_library(ferrite
    src/engine.cpp
    src/order_book.cpp
    src/protocol.cpp)
add_library(ferrite::ferrite ALIAS ferrite)

target_include_directories(ferrite PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(ferrite PUBLIC cxx_std_23)

find_package(Threads REQUIRED)
target_link_libraries(ferrite PUBLIC Threads::Threads)

ferrite_set_warnings(ferrite)
ferrite_enable_sanitizers(ferrite)

if(FERRITE_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_ok OUTPUT ipo_msg)
    if(ipo_ok)
        set_property(TARGET ferrite PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
    else()
        message(WARNING "LTO requested but not supported: ${ipo_msg}")
    endif()
endif()

# ------------------------------------------------------------------ executables

if(FERRITE_BUILD_CLI)
    add_executable(ferrite-cli apps/cli/main.cpp)
    target_link_libraries(ferrite-cli PRIVATE ferrite::ferrite)
    ferrite_set_warnings(ferrite-cli)
    ferrite_enable_sanitizers(ferrite-cli)
endif()

if(FERRITE_BUILD_BENCHMARKS)
    add_executable(ferrite-bench bench/bench_main.cpp)
    target_link_libraries(ferrite-bench PRIVATE ferrite::ferrite)
    ferrite_set_warnings(ferrite-bench)
endif()

if(FERRITE_BUILD_TESTS)
    enable_testing()
    add_executable(ferrite-tests
        tests/test_main.cpp
        tests/test_primitives.cpp
        tests/test_order_book.cpp
        tests/test_protocol_engine.cpp)
    target_link_libraries(ferrite-tests PRIVATE ferrite::ferrite)
    ferrite_set_warnings(ferrite-tests)
    ferrite_enable_sanitizers(ferrite-tests)

    add_test(NAME unit COMMAND ferrite-tests)
    if(FERRITE_BUILD_CLI)
        add_test(NAME cli_smoke
            COMMAND ${CMAKE_COMMAND}
                -DCLI=$<TARGET_FILE:ferrite-cli>
                -DINPUT=${PROJECT_SOURCE_DIR}/examples/session.txt
                -P ${PROJECT_SOURCE_DIR}/cmake/RunCliSmoke.cmake)
    endif()
endif()

# ------------------------------------------------------------------ install

install(TARGETS ferrite EXPORT ferriteTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(FERRITE_BUILD_CLI)
    install(TARGETS ferrite-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(EXPORT ferriteTargets
    NAMESPACE ferrite::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/ferrite)

configure_package_config_file(cmake/ferriteConfig.cmake.in
    ${PROJECT_BINARY_DIR}/ferriteConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/ferrite)
write_basic_package_version_file(${PROJECT_BINARY_DIR}/ferriteConfigVersion.cmake
    COMPATIBILITY SameMajorVersion)
install(FILES
    ${PROJECT_BINARY_DIR}/ferriteConfig.cmake
    ${PROJECT_BINARY_DIR}/ferriteConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/ferrite)
