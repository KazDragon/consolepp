cmake_minimum_required(VERSION 3.22 FATAL_ERROR)
cmake_policy(VERSION 3.22)

option(CONOSOLEPP_COVERAGE  "Build with code coverage options")
option(CONSOLEPP_SANITIZE "Build using sanitizers" "")
option(CONSOLEPP_WITH_TESTS "Build with tests" True)
option(CONSOLEPP_DOC_ONLY "Build only documentation" False)

message("Building Console++ with build type: ${CMAKE_BUILD_TYPE}")
message("Building Console++ with code coverage: ${CONSOLEPP_COVERAGE}")
message("Building Console++ with sanitizers: ${CONSOLEPP_SANITIZE}")
message("Building Console++ with tests: ${CONSOLEPP_WITH_TESTS}")
message("Building Console++ with only documentation: ${CONSOLEPP_DOC_ONLY}")

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Modules")

if (CONSOLEPP_VERSION)
    include(function-parse_version)
    parse_version("${CONSOLEPP_VERSION}" "CONSOLEPP_")
else()
    include(function-git_version)
    git_version(CONSOLEPP)
endif()

message(STATUS "Console++ Version: ${CONSOLEPP_VERSION}")
project(CONSOLEPP VERSION ${CONSOLEPP_VERSION})

# For producing automatically-generated documentation, we use Doxygen.
find_package(Doxygen)

# Add a rule for generating documentation
if (DOXYGEN_FOUND)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/Doxyfile.in
        ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
        @ONLY)

    add_custom_target(consolepp_doc
        ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
        WORKING_DIRECTORY
            ${CMAKE_CURRENT_BINARY_DIR}
        COMMENT
            "Generate API documentation with Doxygen" VERBATIM
    )
endif()

if (CONSOLEPP_DOC_ONLY)
    return()
endif()

set (CMAKE_EXPORT_COMPILE_COMMANDS ON)

# If we are building with tests, then we require the GTest library
if (${CONSOLEPP_WITH_TESTS})
    find_package(GTest CONFIG REQUIRED)
endif()

# Console++ requires at least Boost 1.69.
find_package(Boost CONFIG 1.69.0 REQUIRED)

# GTest imported targets depend on Threads::Threads in this toolchain.
find_package(Threads REQUIRED)

# When building shared objects, etc., we only want to export certain symbols.
# Therefore, we need to generate a header suitable for declaring which
# symbols should be included.
include(GenerateExportHeader)

if (CONSOLEPP_SANITIZE)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=${CONSOLEPP_SANITIZE}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=${CONSOLEPP_SANITIZE}")
endif()

if (CONSOLEPP_COVERAGE)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} --coverage -g -O0")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --coverage")
endif()

add_library(consolepp)
add_library(KazDragon::consolepp ALIAS consolepp)

set(CONSOLEPP_GENERATED_INCLUDE_DIR
    "${PROJECT_BINARY_DIR}/generated/include")
set(CONSOLEPP_GENERATED_EXPORT_HEADER
    "${CONSOLEPP_GENERATED_INCLUDE_DIR}/consolepp/detail/export.hpp")
set(CONSOLEPP_GENERATED_VERSION_HEADER
    "${CONSOLEPP_GENERATED_INCLUDE_DIR}/consolepp/version.hpp")

file(MAKE_DIRECTORY "${CONSOLEPP_GENERATED_INCLUDE_DIR}/consolepp/detail")

target_sources(consolepp
    PRIVATE
        ${CONSOLEPP_GENERATED_EXPORT_HEADER}
        include/consolepp/console.hpp
        include/consolepp/core.hpp
        ${CONSOLEPP_GENERATED_VERSION_HEADER}
)

if (WIN32)
    target_sources(consolepp PRIVATE src/console_windows.cpp)
    target_compile_definitions(consolepp PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
else()
    target_sources(consolepp PRIVATE src/console.cpp)
endif()

target_link_libraries(consolepp
    PUBLIC
        Boost::boost
)

target_include_directories(consolepp
    PUBLIC
        $<BUILD_INTERFACE:${CONSOLEPP_GENERATED_INCLUDE_DIR}>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include/consolepp-${CONSOLEPP_VERSION}>
)

set_target_properties(consolepp
    PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VERSION ${CONSOLEPP_VERSION}
        SOVERSION ${CONSOLEPP_VERSION}
        DEBUG_POSTFIX "d"
)

target_compile_features(consolepp
    PUBLIC
        cxx_std_20
)

target_compile_options(consolepp
    PRIVATE
        # Do not generate warning C4251 (member needs dll linkage) on MSVC
        $<$<CXX_COMPILER_ID:MSVC>:/wd4251>
        # Do not generate warning C4275 (type needs dll linkage) on MSVC
        $<$<CXX_COMPILER_ID:MSVC>:/wd4275>
        # Any warning on MSVC is an error
        $<$<CXX_COMPILER_ID:MSVC>:/WX>

        # Add warnings on g++ and Clang
        $<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>>:-Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wpedantic -Wsign-conversion -Werror -Wno-unused-parameter>
)

generate_export_header(consolepp
    EXPORT_FILE_NAME "${CONSOLEPP_GENERATED_EXPORT_HEADER}"
)

configure_file(
    ${PROJECT_SOURCE_DIR}/include/consolepp/version.hpp.in
    ${CONSOLEPP_GENERATED_VERSION_HEADER}
    @ONLY)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${PROJECT_SOURCE_DIR}/cmake/consolepp-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/consolepp-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/consolepp
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/consolepp-config-version.cmake"
    VERSION
        "${CONSOLEPP_VERSION}"
    COMPATIBILITY AnyNewerVersion
)

export(
    TARGETS
        consolepp
    NAMESPACE
        KazDragon::
    FILE ${PROJECT_BINARY_DIR}/consolepp-targets.cmake
)

install(
    TARGETS
        consolepp
    EXPORT
        consolepp-targets
    ARCHIVE DESTINATION
        ${CMAKE_INSTALL_LIBDIR}/consolepp-${CONSOLEPP_VERSION}
    LIBRARY DESTINATION
        ${CMAKE_INSTALL_LIBDIR}/consolepp-${CONSOLEPP_VERSION}
    RUNTIME DESTINATION
        ${CMAKE_INSTALL_BINDIR}/consolepp-${CONSOLEPP_VERSION}
)

install(
    EXPORT
        consolepp-targets
    NAMESPACE 
        KazDragon::
    DESTINATION
        ${CMAKE_INSTALL_DATADIR}/consolepp-${CONSOLEPP_VERSION}
)

install(
    DIRECTORY
        include/
    DESTINATION
        ${CMAKE_INSTALL_INCLUDEDIR}/consolepp-${CONSOLEPP_VERSION}
)

install(
    FILES
        "${CONSOLEPP_GENERATED_EXPORT_HEADER}"
    DESTINATION
        ${CMAKE_INSTALL_INCLUDEDIR}/consolepp-${CONSOLEPP_VERSION}/consolepp/detail
)

install(
    FILES
        "${CONSOLEPP_GENERATED_VERSION_HEADER}"
    DESTINATION
        ${CMAKE_INSTALL_INCLUDEDIR}/consolepp-${CONSOLEPP_VERSION}/consolepp
)

install(
    FILES
        "${CMAKE_CURRENT_BINARY_DIR}/consolepp-config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/consolepp-config-version.cmake"
    DESTINATION
        ${CMAKE_INSTALL_DATADIR}/consolepp-${CONSOLEPP_VERSION}
)

if (CONSOLEPP_WITH_TESTS)
    enable_testing()

    add_executable(consolepp_tester)

    target_sources(consolepp_tester
        PRIVATE
            test/consolepp-test.cpp
    )

    target_link_libraries(consolepp_tester
        PRIVATE
            consolepp
            GTest::gtest
            GTest::gtest_main
    )

    add_test(consolepp_test consolepp_tester)
endif()

# Add customizations for packaging
set(CPACK_PACKAGE_NAME "Console++")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Console++")
set(CPACK_PACKAGE_VENDOR "Matthew Chaplain")
set(CPACK_PACKAGE_DESCRIPTION_FILE "${PROJECT_SOURCE_DIR}/README.md")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_VERSION_MAJOR ${CONSOLEPP_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${CONSOLEPP_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${CONSOLEPP_VERSION_PATCH})
include(CPack)
