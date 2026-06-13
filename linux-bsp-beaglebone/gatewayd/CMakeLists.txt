# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)
project(gatewayd VERSION 0.1.0 LANGUAGES C)

option(GATEWAYD_BUILD_TESTS "Build the host unit tests" ON)
option(GATEWAYD_WERROR "Treat warnings as errors" ON)
option(GATEWAYD_WITH_MQTT "Build the MQTT uplink against libmosquitto" OFF)
option(GATEWAYD_SANITIZE "ASan and UBSan (host)" OFF)
option(GATEWAYD_COVERAGE "gcov instrumentation (host)" OFF)
option(GATEWAYD_FUZZ "libFuzzer targets (clang)" OFF)
set(GATEWAYD_SQLITE_TARBALL "" CACHE FILEPATH
    "sqlite-autoconf tarball for hosts without libsqlite3-dev (tests only)")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)   # _GNU_SOURCE pieces: signalfd, accept4, getgrouplist

if(NOT GATEWAYD_VERSION)
  execute_process(COMMAND git describe --tags --dirty --always
                  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                  OUTPUT_VARIABLE GATEWAYD_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE
                  ERROR_QUIET)
  if(NOT GATEWAYD_VERSION)
    set(GATEWAYD_VERSION ${PROJECT_VERSION})
  endif()
endif()

# STD-01 compiler flags
set(GW_WARN -Wall -Wextra -Wconversion -Wshadow -Wformat=2 -Wno-sign-conversion)
if(GATEWAYD_WERROR)
  list(APPEND GW_WARN -Werror)
endif()
set(GW_HARDEN -fstack-protector-strong -fPIE)
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
  list(APPEND GW_HARDEN -D_FORTIFY_SOURCE=2)
endif()
set(GW_LINK -pie -Wl,-z,relro,-z,now)
if(GATEWAYD_SANITIZE)
  list(APPEND GW_HARDEN -fsanitize=address,undefined -fno-omit-frame-pointer
       -fno-sanitize-recover=all)
  list(APPEND GW_LINK -fsanitize=address,undefined)
endif()
if(GATEWAYD_COVERAGE)
  list(APPEND GW_HARDEN --coverage -O0)
  list(APPEND GW_LINK --coverage)
endif()

find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)

# SQLite: the system library, or the amalgamation from Buildroot's tarball
find_library(SQLITE3_LIB sqlite3)
find_path(SQLITE3_INC sqlite3.h)
if(SQLITE3_LIB AND SQLITE3_INC)
  add_library(gw_sqlite INTERFACE)
  target_link_libraries(gw_sqlite INTERFACE ${SQLITE3_LIB})
  target_include_directories(gw_sqlite INTERFACE ${SQLITE3_INC})
elseif(GATEWAYD_SQLITE_TARBALL)
  set(_sq ${CMAKE_BINARY_DIR}/sqlite)
  if(NOT EXISTS ${_sq}/sqlite3.c)
    file(ARCHIVE_EXTRACT INPUT ${GATEWAYD_SQLITE_TARBALL} DESTINATION ${_sq}/x)
    file(GLOB _dirs ${_sq}/x/sqlite-autoconf-*)
    file(COPY ${_dirs}/sqlite3.c ${_dirs}/sqlite3.h DESTINATION ${_sq})
  endif()
  add_library(gw_sqlite STATIC ${_sq}/sqlite3.c)
  target_include_directories(gw_sqlite SYSTEM PUBLIC ${_sq})
  target_compile_options(gw_sqlite PRIVATE -w -fPIE)
  target_compile_definitions(gw_sqlite PRIVATE SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION)
else()
  message(FATAL_ERROR "SQLite not found: install libsqlite3-dev or set GATEWAYD_SQLITE_TARBALL")
endif()

# Repo 2's TSN1 image library, vendored at a pinned commit (third_party/PINNED)
add_library(tsn_image STATIC
  third_party/tsn-image/tlv.c third_party/tsn-image/hwid.c
  third_party/tsn-image/keycert.c third_party/tsn-image/verify.c
  third_party/tsn-image/fih.c third_party/tsn-image/sha256.c)
target_include_directories(tsn_image PUBLIC third_party/tsn-image)
target_compile_options(tsn_image PRIVATE -Wall -Wextra ${GW_HARDEN})

add_library(gw_core STATIC
  src/can_port.c src/config.c src/crashrec.c src/ctl.c src/decode.c src/gwlog.c src/iio_reader.c
  src/imgverify.c src/isotp_port.c src/json.c src/loop.c src/nodes.c src/quiet.c src/store.c
  src/uds_client.c src/updater.c src/uplink.c gen/can_table.c)
target_include_directories(gw_core PUBLIC include)
target_compile_options(gw_core PRIVATE ${GW_WARN} ${GW_HARDEN})
target_compile_definitions(gw_core PUBLIC GATEWAYD_VERSION="${GATEWAYD_VERSION}")
target_link_libraries(gw_core PUBLIC tsn_image gw_sqlite OpenSSL::Crypto m)
if(GATEWAYD_WITH_MQTT)
  find_library(MOSQUITTO_LIB mosquitto REQUIRED)
  target_compile_definitions(gw_core PUBLIC GATEWAYD_WITH_MQTT)
  target_link_libraries(gw_core PUBLIC ${MOSQUITTO_LIB})
endif()

add_executable(gatewayd src/main.c)
target_compile_options(gatewayd PRIVATE ${GW_WARN} ${GW_HARDEN})
target_link_options(gatewayd PRIVATE ${GW_LINK})
target_link_libraries(gatewayd PRIVATE gw_core)

add_executable(gwctl src/gwctl.c)
target_compile_options(gwctl PRIVATE ${GW_WARN} ${GW_HARDEN})
target_link_options(gwctl PRIVATE ${GW_LINK})
target_link_libraries(gwctl PRIVATE gw_core)

include(GNUInstallDirs)
install(TARGETS gatewayd gwctl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(GATEWAYD_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
