cmake_minimum_required(VERSION 3.10)

file(READ ${CMAKE_CURRENT_SOURCE_DIR}/../../version.txt PB_VERSION)
string(STRIP ${PB_VERSION} PB_VERSION)

project(pbstate
    VERSION ${PB_VERSION}
    LANGUAGES C
    DESCRIPTION "pbstate"
    HOMEPAGE_URL https://github.com/jonasblixt/punchboot
)

enable_language(C)

set(CMAKE_C_STANDARD 99)

add_compile_options(-Wall -Werror -Wextra -pedantic)

# As the host tests' build (the top level CMakeLists.txt), which passes it on
option(PB_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(PB_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                        -fno-sanitize-recover=undefined)
    string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=address,undefined")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fsanitize=address,undefined")
endif()

include(GNUInstallDirs)


set(PB_STATE_PRIMARY_PART "DEFAULT" CACHE STRING "Default primary partition")
set(PB_STATE_BACKUP_PART "DEFAULT" CACHE STRING "Default backup partition")

# @ONLY "Restrict variable replacement to references of the form @VAR@"
configure_file(src/pbstate.pc.in pbstate.pc @ONLY)

# The state's block and its two copies are pb's own code, the core that pb
# has too (boot.md 3.7); A/B's operations are freestanding, for a bare
# metal application as well
set(LIB_SRC_FILES
    ../../src/lib/crc.c
    ../../src/boot/pbstate_core.c
    src/pbstate_ab.c
    src/pbstate.c
)

# pb's crc32() is the library's own and not zlib's, which has the same name
# and other results: hidden, so that a program that loads zlib too gets
# zlib's, and the library its own. The ABI is pbstate.h's functions: the
# core and A/B's operations are hidden too
set_source_files_properties(
    ../../src/lib/crc.c
    ../../src/boot/pbstate_core.c
    src/pbstate_ab.c
    PROPERTIES COMPILE_OPTIONS -fvisibility=hidden
)

set(LIB_PUBLIC_HEADERS
    src/pbstate.h
)

SET(TOOL_SRC_FILES
    src/main.c
)

set(TOOL_CFLAGS
    -DPROJECT_VERSION="${PROJECT_VERSION}"
)

if ((NOT PB_STATE_PRIMARY_PART STREQUAL "DEFAULT") AND
    (NOT PB_STATE_BACKUP_PART STREQUAL "DEFAULT"))
    set(TOOL_CFLAGS
        -DPRIMARY_PART="${PB_STATE_PRIMARY_PART}"
        -DBACKUP_PART="${PB_STATE_BACKUP_PART}"
        ${TOOL_CFLAGS}
    )
endif()

set(TOOL_LDFLAGS
    ${PROJECT_NAME}
)

add_executable(${PROJECT_NAME}-tool ${TOOL_SRC_FILES})
target_compile_options(${PROJECT_NAME}-tool PRIVATE ${TOOL_CFLAGS})
target_include_directories(${PROJECT_NAME}-tool PRIVATE ../../include)
target_link_libraries(${PROJECT_NAME}-tool ${TOOL_LDFLAGS})

set_target_properties(${PROJECT_NAME}-tool
    PROPERTIES OUTPUT_NAME ${PROJECT_NAME})

add_library(
    ${PROJECT_NAME} SHARED ${LIB_SRC_FILES}
)

target_include_directories(${PROJECT_NAME} PRIVATE ../../include)

set_target_properties(${PROJECT_NAME}
    PROPERTIES
    PUBLIC_HEADER "${LIB_PUBLIC_HEADERS}"
)

set_target_properties(${PROJECT_NAME} PROPERTIES VERSION ${PROJECT_VERSION})
# The ABI version, not the release: programs linked against libpbstate.so.0
# keep working. Bump only when the ABI breaks.
set_target_properties(${PROJECT_NAME} PROPERTIES SOVERSION 0)

install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)

install(TARGETS ${PROJECT_NAME}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/pbstate
)

install(TARGETS ${PROJECT_NAME}-tool
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
