# -----------------------------------------------------------------------------
# ESP-IDF component mode
#
# When this directory is used as an ESP-IDF component (dropped into
# components/, or pulled via idf_component.yml), register the component and
# stop. Everything below is for desktop / standalone CMake.
#
# The Meshtastic-compatible side is header-only. The MeshCore side has one
# source file, src/meshcore_impl.cpp, which holds its crypto backend; on
# ESP-IDF that is the mbedTLS (PSA) backend. A project that never includes
# <meshy/meshcore/meshcore.h> pays nothing for it: the linker drops the
# unreferenced object.  Two more files compile Monocypher (src/monocypher/,
# third-party, 2-clause BSD), which gives that backend the Ed25519 that
# mbedTLS lacks.
#
# A component directory made by copying include/, CMakeLists.txt and
# idf_component.yml, as was enough before the MeshCore side existed, has no
# src/. It is registered header-only, exactly as it used to be, and gives
# the Meshtastic-compatible side and frame identification; the parts of
# the MeshCore side that need its compiled file will not link.
# -----------------------------------------------------------------------------

if(ESP_PLATFORM)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/src/meshcore_impl.cpp")
        set(_meshy_idf_srcs
            "src/meshcore_impl.cpp"
            "src/meshcore_monocypher.cpp"
            "src/meshcore_ed25519_monocypher.cpp")
        set(_meshy_idf_defs MESHY_MESHCORE_CRYPTO_USE_MBEDTLS)
        if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/src/kestrel_impl.cpp")
            list(APPEND _meshy_idf_srcs
                "src/kestrel_impl.cpp"
                "src/kestrel_monocypher_core.cpp"
                "src/kestrel_monocypher.cpp")
            list(APPEND _meshy_idf_defs MESHY_KESTREL_CRYPTO_USE_MONOCYPHER)
        endif()
        idf_component_register(SRCS ${_meshy_idf_srcs}
                               INCLUDE_DIRS "include"
                               REQUIRES mbedtls)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ${_meshy_idf_defs})
        target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
    else()
        idf_component_register(INCLUDE_DIRS "include"
                               REQUIRES mbedtls)
    endif()
    return()
endif()

cmake_minimum_required(VERSION 3.16)

# Read VERSION file for the project version.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" MESHY_VERSION_RAW)
string(STRIP "${MESHY_VERSION_RAW}" MESHY_VERSION)

project(meshy
    VERSION ${MESHY_VERSION}
    DESCRIPTION "C++17 cleanroom library for LoRa mesh protocols: Meshtastic-compatible and MeshCore-compatible (unaffiliated with either)"
    HOMEPAGE_URL "https://github.com/jstockdale/meshy"
    LANGUAGES CXX)

# -----------------------------------------------------------------------------
# meshy::meshy — the Meshtastic-compatible side and the protocol-agnostic
# front door. INTERFACE only: header-only, no compilation step.
# -----------------------------------------------------------------------------

add_library(meshy INTERFACE)
add_library(meshy::meshy ALIAS meshy)

target_include_directories(meshy INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_compile_features(meshy INTERFACE cxx_std_17)

# -----------------------------------------------------------------------------
# Crypto library of the Meshtastic-compatible side (desktop builds)
#
# Linked by library name rather than by the absolute path find_library
# returns, so the exported target in an installed package stays valid if
# the system's library moves.
#
#   MESHY_CRYPTO_BACKEND   MBEDTLS (default) or OPENSSL: the crypto library
#                          of the Meshtastic-compatible side. OPENSSL defines
#                          MESH_CRYPTO_USE_OPENSSL=1 for everything that
#                          links meshy::meshy and links OpenSSL 3's libcrypto
#                          in place of mbedtls. The bytes on the air are the
#                          same. ESP-IDF builds always use mbedtls.
# -----------------------------------------------------------------------------

set(MESHY_CRYPTO_BACKEND "MBEDTLS" CACHE STRING
    "Crypto library of the Meshtastic-compatible side: MBEDTLS or OPENSSL")
set_property(CACHE MESHY_CRYPTO_BACKEND PROPERTY STRINGS MBEDTLS OPENSSL)

if(MESHY_CRYPTO_BACKEND STREQUAL "OPENSSL")
    find_package(OpenSSL 3.0 REQUIRED)
    target_compile_definitions(meshy INTERFACE MESH_CRYPTO_USE_OPENSSL=1)
    # The imported target while building here; the plain library name in the
    # installed package, for the reason given above.
    target_link_libraries(meshy INTERFACE
        $<BUILD_INTERFACE:OpenSSL::Crypto>
        $<INSTALL_INTERFACE:crypto>)
    message(STATUS "meshy: Meshtastic-compatible side uses OpenSSL ${OPENSSL_VERSION}")
elseif(MESHY_CRYPTO_BACKEND STREQUAL "MBEDTLS")
    find_library(MBEDTLS_LIB     mbedtls)
    find_library(MBEDCRYPTO_LIB  mbedcrypto)
    find_library(MBEDX509_LIB    mbedx509)
    if(MBEDTLS_LIB AND MBEDCRYPTO_LIB AND MBEDX509_LIB)
        target_link_libraries(meshy INTERFACE mbedtls mbedcrypto mbedx509)
    else()
        message(WARNING
            "mbedtls libraries not found; consumers must link them explicitly. "
            "On Debian/Ubuntu: apt-get install libmbedtls-dev")
    endif()
else()
    message(FATAL_ERROR
        "MESHY_CRYPTO_BACKEND must be MBEDTLS or OPENSSL (got '${MESHY_CRYPTO_BACKEND}')")
endif()

# -----------------------------------------------------------------------------
# meshy::meshcore — the MeshCore-compatible side
#
# Its headers live beside the others, under include/meshy/meshcore/, and
# are usable from the meshy target alone: define
# MESHY_MESHCORE_IMPLEMENTATION and one MESHY_MESHCORE_CRYPTO_USE_* macro in
# one source file of your own (see include/meshy/meshcore/meshcore.h).
#
# The targets below do that for you:
#
#   meshy::meshcore           the headers plus the one compiled translation
#                             unit that holds the crypto backend
#   meshy::meshcore_headers   the headers only
#
#   MESHY_BUILD_MESHCORE            AUTO (default), ON or OFF. AUTO builds the
#                                   targets when a usable crypto library is
#                                   found and says so when one is not.
#   MESHY_MESHCORE_CRYPTO_BACKEND   AUTO (default), OPENSSL, MBEDTLS or NULL.
#                                   AUTO prefers OpenSSL 3, then mbedTLS 3.
#                                   NULL links nothing and reports every
#                                   primitive as unavailable; it exists to
#                                   build and test the half of the codec
#                                   that needs no cryptography.
# -----------------------------------------------------------------------------

set(MESHY_BUILD_MESHCORE "AUTO" CACHE STRING "Build the MeshCore library target: AUTO, ON or OFF")
set_property(CACHE MESHY_BUILD_MESHCORE PROPERTY STRINGS AUTO ON OFF)
set(MESHY_MESHCORE_CRYPTO_BACKEND "AUTO" CACHE STRING "MeshCore crypto backend: AUTO, OPENSSL, MBEDTLS or NULL")
set_property(CACHE MESHY_MESHCORE_CRYPTO_BACKEND PROPERTY STRINGS AUTO OPENSSL MBEDTLS NULL)

# The MeshCore support level has its own version, stated in the header.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/meshy/meshcore/detail/common.h" _meshy_meshcore_version_lines
     REGEX "^#define MESHY_MESHCORE_VERSION_(MAJOR|MINOR|PATCH) ")
foreach(_part MAJOR MINOR PATCH)
    string(REGEX MATCH "MESHY_MESHCORE_VERSION_${_part} ([0-9]+)" _m "${_meshy_meshcore_version_lines}")
    if(NOT _m)
        message(FATAL_ERROR "MESHY_MESHCORE_VERSION_${_part} not found in include/meshy/meshcore/detail/common.h")
    endif()
    set(MESHY_MESHCORE_VERSION_${_part} "${CMAKE_MATCH_1}")
endforeach()
set(MESHY_MESHCORE_VERSION_STRING
    "${MESHY_MESHCORE_VERSION_MAJOR}.${MESHY_MESHCORE_VERSION_MINOR}.${MESHY_MESHCORE_VERSION_PATCH}")

set(_meshy_meshcore_build OFF)
if(NOT MESHY_BUILD_MESHCORE STREQUAL "OFF")
    set(_meshy_meshcore_backend "${MESHY_MESHCORE_CRYPTO_BACKEND}")
    if(_meshy_meshcore_backend STREQUAL "AUTO")
        set(_meshy_meshcore_backend "")
        find_package(OpenSSL 3.0 QUIET)
        if(OpenSSL_FOUND)
            set(_meshy_meshcore_backend "OPENSSL")
        else()
            # mbedTLS 3 or newer: the backend uses its PSA interface.
            find_path(_meshy_meshcore_probe_inc NAMES mbedtls/build_info.h)
            if(_meshy_meshcore_probe_inc AND MBEDCRYPTO_LIB)
                set(_meshy_meshcore_backend "MBEDTLS")
            endif()
        endif()
    endif()

    if(_meshy_meshcore_backend STREQUAL "")
        if(MESHY_BUILD_MESHCORE STREQUAL "ON")
            message(FATAL_ERROR
                "MESHY_BUILD_MESHCORE=ON but no crypto library for it was found. Install "
                "OpenSSL 3 (libssl-dev) or mbedTLS 3, or pass "
                "-DMESHY_MESHCORE_CRYPTO_BACKEND=NULL for a build without cryptography.")
        endif()
        message(STATUS
            "meshy: MeshCore target not built: neither OpenSSL 3 nor mbedTLS 3 was found. "
            "The headers are still installed and usable. (-DMESHY_BUILD_MESHCORE=OFF silences this.)")
    elseif(NOT _meshy_meshcore_backend MATCHES "^(OPENSSL|MBEDTLS|NULL)$")
        message(FATAL_ERROR
            "MESHY_MESHCORE_CRYPTO_BACKEND must be AUTO, OPENSSL, MBEDTLS or NULL "
            "(got '${MESHY_MESHCORE_CRYPTO_BACKEND}')")
    else()
        set(_meshy_meshcore_build ON)
    endif()
endif()

if(_meshy_meshcore_build)
    # The sub-builds (tests, tools, fuzzer) read the resolved name.
    set(MESHY_MESHCORE_CRYPTO_BACKEND "${_meshy_meshcore_backend}" CACHE STRING
        "MeshCore crypto backend: AUTO, OPENSSL, MBEDTLS or NULL" FORCE)
    set(_meshy_meshcore_backend_define MESHY_MESHCORE_CRYPTO_USE_${_meshy_meshcore_backend})
    message(STATUS "meshy: MeshCore ${MESHY_MESHCORE_VERSION_STRING}, crypto backend = ${_meshy_meshcore_backend}")

    # The MeshCore code builds cleanly under this warning set on every
    # supported toolchain; its own targets are compiled with it.
    add_library(meshy_meshcore_warnings INTERFACE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(meshy_meshcore_warnings INTERFACE
            -Wall -Wextra -Wpedantic
            -Wshadow -Wconversion -Wsign-conversion
            -Wnon-virtual-dtor -Wold-style-cast
            -Wcast-align -Wunused -Woverloaded-virtual
            -Wdouble-promotion -Wformat=2)
    elseif(MSVC)
        target_compile_options(meshy_meshcore_warnings INTERFACE /W4)
    endif()

    add_library(meshy_meshcore_headers INTERFACE)
    add_library(meshy::meshcore_headers ALIAS meshy_meshcore_headers)
    target_include_directories(meshy_meshcore_headers INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    target_compile_features(meshy_meshcore_headers INTERFACE cxx_std_17)

    add_library(meshy_meshcore_impl STATIC src/meshcore_impl.cpp)
    add_library(meshy::meshcore ALIAS meshy_meshcore_impl)
    set_target_properties(meshy_meshcore_impl PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_link_libraries(meshy_meshcore_impl
        PUBLIC  meshy_meshcore_headers
        PRIVATE $<BUILD_INTERFACE:meshy_meshcore_warnings>)
    target_compile_definitions(meshy_meshcore_impl PRIVATE ${_meshy_meshcore_backend_define})

    if(_meshy_meshcore_backend STREQUAL "OPENSSL")
        find_package(OpenSSL 3.0 REQUIRED)
        target_link_libraries(meshy_meshcore_impl PUBLIC OpenSSL::Crypto)
    elseif(_meshy_meshcore_backend STREQUAL "MBEDTLS")
        # -DMBEDTLS_DIR=/path/to/install points at an mbedTLS other than the
        # system one.
        if(MBEDTLS_DIR)
            set(_meshy_meshcore_mbedtls_hints HINTS "${MBEDTLS_DIR}/include" "${MBEDTLS_DIR}/lib")
        else()
            set(_meshy_meshcore_mbedtls_hints "")
        endif()
        find_path(MESHY_MESHCORE_MBEDTLS_INCLUDE_DIR NAMES mbedtls/version.h
            ${_meshy_meshcore_mbedtls_hints} REQUIRED)
        find_library(MESHY_MESHCORE_MBEDTLS_CRYPTO_LIB NAMES mbedcrypto
            ${_meshy_meshcore_mbedtls_hints} REQUIRED)
        message(STATUS "meshy: MeshCore mbedTLS include = ${MESHY_MESHCORE_MBEDTLS_INCLUDE_DIR}")
        message(STATUS "meshy: MeshCore mbedTLS crypto  = ${MESHY_MESHCORE_MBEDTLS_CRYPTO_LIB}")
        target_include_directories(meshy_meshcore_impl PUBLIC "${MESHY_MESHCORE_MBEDTLS_INCLUDE_DIR}")
        target_link_libraries(meshy_meshcore_impl PUBLIC "${MESHY_MESHCORE_MBEDTLS_CRYPTO_LIB}")
        # mbedTLS has no Ed25519. Monocypher (src/monocypher/, third-party,
        # vendored unchanged, 2-clause BSD) provides it, compiled as C++ in
        # a namespace of its own by these two files.
        target_sources(meshy_meshcore_impl PRIVATE
            src/meshcore_monocypher.cpp
            src/meshcore_ed25519_monocypher.cpp)
    endif()
endif()

# -----------------------------------------------------------------------------
# meshy::kestrel — Kestrel v1 (RFC-0001..RFC-0006)
#
# Defaults to the vendored Monocypher 4.0.3 backend (zero external crypto
# dependencies, identical on desktop and ESP-IDF). Also supports OPENSSL
# (OpenSSL 3) and NULL (fail-closed codec-only mode).
# -----------------------------------------------------------------------------

set(MESHY_BUILD_KESTREL "AUTO" CACHE STRING "Build the Kestrel v1 library target: AUTO, ON or OFF")
set_property(CACHE MESHY_BUILD_KESTREL PROPERTY STRINGS AUTO ON OFF)
set(MESHY_KESTREL_CRYPTO_BACKEND "AUTO" CACHE STRING "Kestrel crypto backend: AUTO, MONOCYPHER, OPENSSL or NULL")
set_property(CACHE MESHY_KESTREL_CRYPTO_BACKEND PROPERTY STRINGS AUTO MONOCYPHER OPENSSL NULL)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/meshy/kestrel/detail/common.h" _meshy_kestrel_version_lines
     REGEX "^#define MESHY_KESTREL_VERSION_(MAJOR|MINOR|PATCH) ")
foreach(_part MAJOR MINOR PATCH)
    string(REGEX MATCH "MESHY_KESTREL_VERSION_${_part} ([0-9]+)" _m "${_meshy_kestrel_version_lines}")
    if(NOT _m)
        message(FATAL_ERROR "MESHY_KESTREL_VERSION_${_part} not found in include/meshy/kestrel/detail/common.h")
    endif()
    set(MESHY_KESTREL_VERSION_${_part} "${CMAKE_MATCH_1}")
endforeach()
set(MESHY_KESTREL_VERSION_STRING
    "${MESHY_KESTREL_VERSION_MAJOR}.${MESHY_KESTREL_VERSION_MINOR}.${MESHY_KESTREL_VERSION_PATCH}")

set(_meshy_kestrel_build OFF)
if(NOT MESHY_BUILD_KESTREL STREQUAL "OFF")
    set(_meshy_kestrel_backend "${MESHY_KESTREL_CRYPTO_BACKEND}")
    if(_meshy_kestrel_backend STREQUAL "AUTO")
        set(_meshy_kestrel_backend "MONOCYPHER")
    endif()
    if(NOT _meshy_kestrel_backend MATCHES "^(MONOCYPHER|OPENSSL|NULL)$")
        message(FATAL_ERROR
            "MESHY_KESTREL_CRYPTO_BACKEND must be AUTO, MONOCYPHER, OPENSSL or NULL "
            "(got '${MESHY_KESTREL_CRYPTO_BACKEND}')")
    endif()
    set(_meshy_kestrel_build ON)
endif()

if(_meshy_kestrel_build)
    set(MESHY_KESTREL_CRYPTO_BACKEND "${_meshy_kestrel_backend}" CACHE STRING
        "Kestrel crypto backend: AUTO, MONOCYPHER, OPENSSL or NULL" FORCE)
    set(_meshy_kestrel_backend_define MESHY_KESTREL_CRYPTO_USE_${_meshy_kestrel_backend})
    message(STATUS "meshy: Kestrel ${MESHY_KESTREL_VERSION_STRING}, crypto backend = ${_meshy_kestrel_backend}")

    add_library(meshy_kestrel_warnings INTERFACE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(meshy_kestrel_warnings INTERFACE
            -Wall -Wextra -Wpedantic
            -Wshadow -Wconversion -Wsign-conversion
            -Wnon-virtual-dtor -Wold-style-cast
            -Wcast-align -Wunused -Woverloaded-virtual
            -Wdouble-promotion -Wformat=2)
    elseif(MSVC)
        target_compile_options(meshy_kestrel_warnings INTERFACE /W4)
    endif()

    add_library(meshy_kestrel_headers INTERFACE)
    add_library(meshy::kestrel_headers ALIAS meshy_kestrel_headers)
    target_include_directories(meshy_kestrel_headers INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    target_compile_features(meshy_kestrel_headers INTERFACE cxx_std_17)

    add_library(meshy_kestrel_impl STATIC src/kestrel_impl.cpp)
    add_library(meshy::kestrel ALIAS meshy_kestrel_impl)
    set_target_properties(meshy_kestrel_impl PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_link_libraries(meshy_kestrel_impl
        PUBLIC  meshy_kestrel_headers
        PRIVATE $<BUILD_INTERFACE:meshy_kestrel_warnings>)
    target_compile_definitions(meshy_kestrel_impl PRIVATE ${_meshy_kestrel_backend_define})

    if(_meshy_kestrel_backend STREQUAL "MONOCYPHER")
        target_include_directories(meshy_kestrel_impl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_sources(meshy_kestrel_impl PRIVATE
            src/kestrel_monocypher_core.cpp
            src/kestrel_monocypher.cpp)
    elseif(_meshy_kestrel_backend STREQUAL "OPENSSL")
        find_package(OpenSSL 3.0 REQUIRED)
        target_link_libraries(meshy_kestrel_impl PUBLIC OpenSSL::Crypto)
    endif()
endif()

# -----------------------------------------------------------------------------
# Tests and examples (built only when meshy is the top-level project)
# -----------------------------------------------------------------------------

if(CMAKE_PROJECT_NAME STREQUAL PROJECT_NAME)
    option(MESHY_BUILD_TESTS    "Build the conformance test runner" ON)
    option(MESHY_BUILD_EXAMPLES "Build the example programs"        OFF)

    if(MESHY_BUILD_TESTS)
        find_path(NLOHMANN_JSON_INCLUDE nlohmann/json.hpp)
        if(NLOHMANN_JSON_INCLUDE)
            add_executable(run_vectors tests/run_vectors.cpp)
            target_link_libraries(run_vectors PRIVATE meshy)
            target_include_directories(run_vectors PRIVATE ${NLOHMANN_JSON_INCLUDE})

            enable_testing()
            add_test(NAME conformance
                COMMAND run_vectors ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vectors)
        else()
            message(WARNING "nlohmann/json not found; test runner disabled. "
                            "On Debian/Ubuntu: apt-get install nlohmann-json3-dev")
        endif()
    endif()

    if(MESHY_BUILD_EXAMPLES)
        foreach(ex 01_decode_frame 02_build_text_broadcast 03_session_round_trip 04_relay
                   05_two_protocols 06_three_protocols)
            add_executable(${ex} examples/${ex}.cpp)
            target_link_libraries(${ex} PRIVATE meshy)
        endforeach()
    endif()

    # MeshCore: unit tests, the example (which is also a test), the
    # fuzzer and the host tools. Each is on or off by its own option.
    if(_meshy_meshcore_build)
        option(MESHY_MESHCORE_BUILD_TESTS    "Build the MeshCore tests"    ON)
        option(MESHY_MESHCORE_BUILD_EXAMPLES "Build the MeshCore examples" ON)
        option(MESHY_MESHCORE_BUILD_TOOLS
            "Build mc-inspect and register the meshy-meshcore-sdr selftest" OFF)
        if(MESHY_MESHCORE_BUILD_TESTS)
            include(CTest)
            if(BUILD_TESTING)
                # These tests generate their vector headers with Python 3.
                # The plain `cmake -S . -B build` is also what a machine set
                # up for the Meshtastic-compatible side alone runs, and that
                # side needs no Python, so under AUTO a missing interpreter
                # leaves the tests out and says so. Asking for the MeshCore
                # side by name keeps the hard error in tests/meshcore, so
                # its tests cannot go missing quietly from a build that is
                # there to run them. tests/test_cmake_deps.sh holds all
                # three cases.
                find_package(Python3 COMPONENTS Interpreter QUIET)
                if(Python3_Interpreter_FOUND OR MESHY_BUILD_MESHCORE STREQUAL "ON")
                    add_subdirectory(tests/meshcore)
                else()
                    message(WARNING
                        "meshy: MeshCore tests not built: they generate their vector headers "
                        "with Python 3 and no interpreter was found. The meshy::meshcore "
                        "library and its example are still built. Install python3 to run the "
                        "tests; -DMESHY_MESHCORE_BUILD_TESTS=OFF silences this.")
                endif()
            endif()
        endif()
        if(MESHY_MESHCORE_BUILD_EXAMPLES)
            add_subdirectory(examples/meshcore)
        endif()
        if(MESHY_MESHCORE_BUILD_TOOLS)
            add_subdirectory(tools/meshcore)
        endif()
    endif()

    if(_meshy_kestrel_build)
        option(MESHY_KESTREL_BUILD_TESTS    "Build the Kestrel v1 tests"    ON)
        option(MESHY_KESTREL_BUILD_EXAMPLES "Build the Kestrel v1 examples" ON)
        if(MESHY_KESTREL_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/kestrel")
            include(CTest)
            if(BUILD_TESTING)
                add_subdirectory(tests/kestrel)
            endif()
        endif()
        if(MESHY_KESTREL_BUILD_EXAMPLES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/kestrel")
            add_subdirectory(examples/kestrel)
        endif()
    endif()
endif()

# -----------------------------------------------------------------------------
# Install / export — supports find_package(meshy) from an installed prefix
# -----------------------------------------------------------------------------

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(MESHY_CMAKE_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/meshy)

install(DIRECTORY include/meshy
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(TARGETS meshy
        EXPORT meshyTargets)

install(EXPORT meshyTargets
        FILE meshyTargets.cmake
        NAMESPACE meshy::
        DESTINATION ${MESHY_CMAKE_DIR})

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/meshyConfig.cmake"
     "include(\"\${CMAKE_CURRENT_LIST_DIR}/meshyTargets.cmake\")\n")

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/meshyConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/meshyConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/meshyConfigVersion.cmake"
    DESTINATION ${MESHY_CMAKE_DIR})
