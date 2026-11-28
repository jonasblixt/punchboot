# Host build of punchboot, used for testing.
#
# This builds punchboot as a native Linux process (src/plat/host,
# src/board/host), plus C unit tests (tests/unit), and registers the unit
# and integration tests (tests/integration) with CTest. The firmware for
# real targets is still built with the top level Makefile.
#
#   cmake -S . -B build-host
#   cmake --build build-host
#   ctest --test-dir build-host --output-on-failure
#
# Options:
#   -DPB_SANITIZE=ON   Build with AddressSanitizer and UBSan
#   -DPB_COVERAGE=ON   Build with gcov instrumentation

cmake_minimum_required(VERSION 3.20)

file(READ ${CMAKE_CURRENT_SOURCE_DIR}/version.txt PB_VERSION)
string(STRIP ${PB_VERSION} PB_VERSION)

project(punchboot-host VERSION ${PB_VERSION} LANGUAGES C)

option(PB_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(PB_COVERAGE "Build with gcov instrumentation" OFF)

set(PB_DEFCONFIG ${CMAKE_CURRENT_SOURCE_DIR}/configs/host_defconfig CACHE FILEPATH
    "Kconfig defconfig for the host build")
set(MBEDTLS_DIR $ENV{MBEDTLS_DIR} CACHE PATH "Mbed TLS source directory")

if(NOT EXISTS ${MBEDTLS_DIR}/library/ecdsa.c)
    message(FATAL_ERROR "MBEDTLS_DIR (${MBEDTLS_DIR}) does not point to Mbed TLS sources")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Kconfig: generate config.h from the host defconfig at configure time
file(GLOB_RECURSE PB_KCONFIG_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*Kconfig)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PB_DEFCONFIG} ${PB_KCONFIG_FILES})

execute_process(
    COMMAND ${CMAKE_COMMAND} -E env KCONFIG_CONFIG=${PB_DEFCONFIG}
            ${Python3_EXECUTABLE} scripts/genconfig.py
            --header-path ${CMAKE_CURRENT_BINARY_DIR}/config.h
            --config-out ${CMAKE_CURRENT_BINARY_DIR}/.config
            src/Kconfig
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND_ERROR_IS_FATAL ANY
)

# Common compile settings for everything built from the punchboot tree
add_library(pb_host_flags INTERFACE)

target_compile_options(pb_host_flags INTERFACE
    -std=gnu99
    -g
    -Wall
    -Wextra
    -Wshadow
    -Wvla
    -include ${CMAKE_CURRENT_SOURCE_DIR}/src/plat/host/compat.h
)

# The banner's version (F-231): the firmware's Makefile writes the commit into
# it, the host build has the numbers
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/pb_build_version.h
     CONTENT "#define PB_BUILD_VERSION PB_VERSION\n")

target_compile_definitions(pb_host_flags INTERFACE
    PB_VERSION="${PB_VERSION}"
    LOGLEVEL=3
    MBEDTLS_CONFIG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/src/drivers/crypto/mbedtls/mbedtls_config.h"
)

target_include_directories(pb_host_flags INTERFACE
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/include/fdt
    ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/host/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plat/host/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/board/host/include
    ${MBEDTLS_DIR}/include
)

if(PB_SANITIZE)
    target_compile_options(pb_host_flags INTERFACE
        -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    target_link_options(pb_host_flags INTERFACE -fsanitize=address,undefined)
endif()

if(PB_COVERAGE)
    target_compile_options(pb_host_flags INTERFACE --coverage)
    target_link_options(pb_host_flags INTERFACE --coverage)
endif()

# Mbed TLS, built from the same sources and config as the firmware
set(PB_MBEDTLS_SOURCES
    asn1parse.c asn1write.c bignum.c bignum_core.c constant_time.c ecdsa.c
    ecp.c ecp_curves.c error.c gcm.c hash_info.c md.c md5.c
    memory_buffer_alloc.c oid.c pk.c pk_wrap.c pkparse.c pkwrite.c
    platform.c platform_util.c sha256.c sha512.c
)
list(TRANSFORM PB_MBEDTLS_SOURCES PREPEND ${MBEDTLS_DIR}/library/)

add_library(pb_mbedtls STATIC ${PB_MBEDTLS_SOURCES})
target_link_libraries(pb_mbedtls PRIVATE pb_host_flags)
target_include_directories(pb_mbedtls PUBLIC ${MBEDTLS_DIR}/include)
target_compile_options(pb_mbedtls PRIVATE -w)

# Libraries shared by the firmware core and the unit tests
file(GLOB PB_FDT_SOURCES src/lib/fdt/*.c)
file(GLOB PB_UUID_SOURCES src/lib/uuid/*.c)

add_library(pb_lib STATIC
    src/lib/bpak.c
    src/lib/crc.c
    src/lib/stage.c
    src/lib/der_helpers.c
    ${PB_FDT_SOURCES}
    ${PB_UUID_SOURCES}
)
target_link_libraries(pb_lib PUBLIC pb_host_flags)

# The trust anchors, generated like in the firmware build, from the keys of
# pki/dev-keys.mk (board.md 7)
set(PB_DEV_KEYS
    0 pb-development  ${CMAKE_CURRENT_SOURCE_DIR}/pki/secp256r1-pub-key.der
    1 pb-development2 ${CMAKE_CURRENT_SOURCE_DIR}/pki/secp384r1-pub-key.der
    2 pb-development3 ${CMAKE_CURRENT_SOURCE_DIR}/pki/secp521r1-pub-key.der
)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/trust_anchors.c
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen-trust-anchors.py
            ${PB_DEV_KEYS} > ${CMAKE_CURRENT_BINARY_DIR}/trust_anchors.c
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen-trust-anchors.py
            ${CMAKE_CURRENT_SOURCE_DIR}/pki/secp256r1-pub-key.der
            ${CMAKE_CURRENT_SOURCE_DIR}/pki/secp384r1-pub-key.der
            ${CMAKE_CURRENT_SOURCE_DIR}/pki/secp521r1-pub-key.der
    VERBATIM
)

# The trust anchors are their own library, so the unit tests can link it
add_library(pb_trust_anchors STATIC ${CMAKE_CURRENT_BINARY_DIR}/trust_anchors.c)
target_link_libraries(pb_trust_anchors PUBLIC pb_host_flags)

# The firmware core: everything that is not arch, platform or board specific.
# An object library: every file of it is linked into pb-host, as every object
# is into the firmware, so a task (pb/task.h) in a file that nothing refers
# to runs (F-407). tests/make/check_host_link.py checks it.
set(PB_CORE_SOURCES
    src/main.c
    src/bio.c
    src/board.c
    src/console.c
    src/log.c
    src/log_source.c
    src/plat_info.c
    src/crypto.c
    src/crypto_sw.c
    src/delay.c
    src/dma.c
    src/device_uuid.c
    src/ramlog.c
    src/rot.c
    src/slc.c
    src/wire.c
    src/boot/ab_state.c
    src/boot/boot.c
    src/boot/policy.c
    src/boot/policy_chain.c
    src/boot/policy_fixed.c
    src/boot/dtb.c
    src/boot/image_helpers.c
    src/boot/image.c
    src/boot/install.c
    src/boot/pb_copies.c
    src/cm/cm_main.c
    src/cm/cm_auth.c
    src/cm/cm_board.c
    src/cm/cm_boot.c
    src/cm/cm_device.c
    src/cm/cm_part.c
    src/cm/cm_slc.c
    src/cm/commands.c
    src/drivers/crypto/mbedtls/mbedtls_pb.c
    src/drivers/fuse/test_fuse_bio.c
    src/drivers/partition/gpt.c
    src/drivers/partition/static.c
)
add_library(pb_core OBJECT ${PB_CORE_SOURCES})
target_link_libraries(pb_core PUBLIC pb_lib pb_mbedtls pb_trust_anchors)
# The host platform provides the process entry point and calls pb_main
set_source_files_properties(src/main.c PROPERTIES COMPILE_DEFINITIONS main=pb_main)

# punchboot as a native process
set(PB_HOST_SOURCES
    src/arch/host/arch.c
    src/plat/host/disk.c
    src/plat/host/main.c
    src/plat/host/nor.c
    src/plat/host/plat.c
    src/plat/host/socket.c
    src/board/host/board.c
)
add_executable(pb-host ${PB_HOST_SOURCES})
target_link_libraries(pb-host PRIVATE pb_core)
# fopencookie(), for the console stream
set_source_files_properties(src/plat/host/plat.c PROPERTIES COMPILE_DEFINITIONS _GNU_SOURCE)

# No image data region of a board's may hold punchboot itself, which the check
# of the board's list finds through linker script symbols on target. Place a
# fake punchboot, 'pb' and 'buffers', at the start of the emulated RAM: the
# host board's region starts above it. -no-pie keeps the absolute symbols
# absolute.
set(PB_HOST_LINK_OPTIONS
    -no-pie
    -Wl,--defsym=_pb_start=0x40000000
    -Wl,--defsym=_pb_end=0x40100000
    -Wl,--defsym=_buffers_start=0x40100000
    -Wl,--defsym=_buffers_end=0x40120000
)
target_link_options(pb-host PRIVATE ${PB_HOST_LINK_OPTIONS})

# A second pb-host, from configs/host_speculative_defconfig: the host's
# watchdog fake armed and A/B's speculative mode, which depends on a watchdog
# (boot.md 3.6, F-341). The core and the host's files are built again with
# its own config.h, first on their include path; the libraries are the
# default's, which nothing the two configurations differ in reaches.
set(PB_SPECULATIVE_DIR ${CMAKE_CURRENT_BINARY_DIR}/speculative)
set(PB_SPECULATIVE_DEFCONFIG ${CMAKE_CURRENT_SOURCE_DIR}/configs/host_speculative_defconfig)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PB_SPECULATIVE_DEFCONFIG})
file(MAKE_DIRECTORY ${PB_SPECULATIVE_DIR})

execute_process(
    COMMAND ${CMAKE_COMMAND} -E env KCONFIG_CONFIG=${PB_SPECULATIVE_DEFCONFIG}
            ${Python3_EXECUTABLE} scripts/genconfig.py
            --header-path ${PB_SPECULATIVE_DIR}/config.h
            --config-out ${PB_SPECULATIVE_DIR}/.config
            src/Kconfig
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND_ERROR_IS_FATAL ANY
)

add_library(pb_core_speculative OBJECT ${PB_CORE_SOURCES})
target_include_directories(pb_core_speculative BEFORE PRIVATE ${PB_SPECULATIVE_DIR})
target_link_libraries(pb_core_speculative PUBLIC pb_lib pb_mbedtls pb_trust_anchors)

add_executable(pb-host-speculative ${PB_HOST_SOURCES})
target_include_directories(pb-host-speculative BEFORE PRIVATE ${PB_SPECULATIVE_DIR})
target_link_libraries(pb-host-speculative PRIVATE pb_core_speculative)
target_link_options(pb-host-speculative PRIVATE ${PB_HOST_LINK_OPTIONS})

enable_testing()
add_subdirectory(tests/unit)
add_subdirectory(tests/compat)
add_subdirectory(tests/doc)
add_subdirectory(tests/make)
add_subdirectory(tests/integration)
