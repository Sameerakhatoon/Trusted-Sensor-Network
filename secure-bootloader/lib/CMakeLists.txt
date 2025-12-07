# SPDX-License-Identifier: Apache-2.0
#
# Libraries that compile unchanged on the host and on the target (C7).
# Repo 3 consumes tsn::bootstate and tsn::image through add_subdirectory()
# of this directory (or FetchContent of the repo with SOURCE_SUBDIR lib);
# they depend on nothing bootloader-only.

set(TSN_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(TSN_TP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)

# Monocypher 4.0.2, vendored unmodified (hash checked by CI and test_vendor).
add_library(tsn_monocypher STATIC
  ${TSN_TP_DIR}/monocypher/monocypher.c
  ${TSN_TP_DIR}/monocypher/optional/monocypher-ed25519.c)
target_include_directories(tsn_monocypher PUBLIC
  ${TSN_TP_DIR}/monocypher ${TSN_TP_DIR}/monocypher/optional)
target_compile_options(tsn_monocypher PRIVATE -w)
if(TSN_SANITIZE AND NOT CMAKE_CROSSCOMPILING)
  target_compile_options(tsn_monocypher PRIVATE -fsanitize=address,undefined)
endif()

add_library(tsn_layout INTERFACE)
target_include_directories(tsn_layout INTERFACE ${TSN_LIB_DIR}/layout)

add_library(tsn_fih STATIC fih/fih.c fih/fih_rand_weak.c)
target_include_directories(tsn_fih PUBLIC ${TSN_LIB_DIR}/fih)
if(NOT CMAKE_CROSSCOMPILING)
  target_compile_definitions(tsn_fih PUBLIC TSN_FIH_TEST_HOOKS)
endif()
tsn_first_party(tsn_fih)

add_library(tsn_crypto STATIC crypto/sha256.c crypto/ed25519_port.c)
target_include_directories(tsn_crypto PUBLIC ${TSN_LIB_DIR}/crypto)
target_link_libraries(tsn_crypto PUBLIC tsn_fih tsn_monocypher)
tsn_first_party(tsn_crypto)

add_library(tsn_transport STATIC transport/crc32.c transport/cobs.c transport/isotp.c)
target_include_directories(tsn_transport PUBLIC ${TSN_LIB_DIR}/transport)
tsn_first_party(tsn_transport)

add_library(tsn_bootstate STATIC bootstate/bootstate.c bootstate/otp_counter.c)
target_include_directories(tsn_bootstate PUBLIC ${TSN_LIB_DIR}/bootstate)
target_link_libraries(tsn_bootstate PUBLIC tsn_layout PRIVATE tsn_transport)
target_compile_definitions(tsn_bootstate PUBLIC
  TSN_BS_RECORDS_PER_SECTOR=${TSN_BS_RECORDS_PER_SECTOR}u)
tsn_first_party(tsn_bootstate)

# The bootloader's own copy, with the bootloader-only transition call and,
# in the prod profile, the OTP counters.
add_library(tsn_bootstate_bl STATIC bootstate/bootstate.c bootstate/otp_counter.c)
target_include_directories(tsn_bootstate_bl PUBLIC ${TSN_LIB_DIR}/bootstate)
target_link_libraries(tsn_bootstate_bl PUBLIC tsn_layout PRIVATE tsn_transport)
target_compile_definitions(tsn_bootstate_bl PUBLIC TSN_BOOTLOADER
  TSN_BS_RECORDS_PER_SECTOR=${TSN_BS_RECORDS_PER_SECTOR}u)
if(TSN_PROFILE STREQUAL "prod" OR NOT CMAKE_CROSSCOMPILING)
  # Host tests always build the real OTP logic (UT-17 to UT-19).
  target_compile_definitions(tsn_bootstate_bl PUBLIC TSN_OTP_COUNTERS=1)
endif()
tsn_first_party(tsn_bootstate_bl)

add_library(tsn_image STATIC image/tlv.c image/keycert.c image/hwid.c image/verify.c)
target_include_directories(tsn_image PUBLIC ${TSN_LIB_DIR}/image)
target_link_libraries(tsn_image PUBLIC tsn_crypto tsn_fih tsn_layout)
tsn_first_party(tsn_image)

add_library(tsn::bootstate ALIAS tsn_bootstate)
add_library(tsn::image ALIAS tsn_image)

# UDS server and the bootloader's services (bootloader-only: they write
# the boot state through bs_boot_transition).
function(tsn_uds_lib name sa)
  add_library(${name} STATIC uds/uds_server.c uds/uds_boot_services.c uds/uds_did.c)
  target_include_directories(${name} PUBLIC ${TSN_LIB_DIR}/uds)
  target_link_libraries(${name} PUBLIC tsn_bootstate_bl tsn_image tsn_transport tsn_layout)
  target_compile_definitions(${name} PUBLIC TSN_SECURITY_ACCESS=${sa}
    PRIVATE TSN_BL_VERSION_STR="TSNBL ${PROJECT_VERSION}")
  tsn_first_party(${name})
endfunction()
if(TSN_SECURITY_ACCESS)
  tsn_uds_lib(tsn_uds 1)
else()
  tsn_uds_lib(tsn_uds 0)
endif()
if(NOT CMAKE_CROSSCOMPILING)
  tsn_uds_lib(tsn_uds_sa 1)
endif()

# The compiled-in root public keys (published contract): dev table from
# keys/dev/roots.json; a prod build uses keys/root_keys_prod.c once the
# ceremony has produced it, and the dev table until then (every dev
# certificate still carries the DEV flag, which a prod build refuses).
if(TSN_PROFILE STREQUAL "prod" AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/keys/root_keys_prod.c)
  set(TSN_ROOTS_C ${CMAKE_CURRENT_SOURCE_DIR}/keys/root_keys_prod.c)
else()
  set(TSN_ROOTS_C ${CMAKE_CURRENT_SOURCE_DIR}/keys/root_keys_dev.c)
endif()
add_library(tsn_root_keys STATIC ${TSN_ROOTS_C})
target_include_directories(tsn_root_keys PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/keys)
tsn_first_party(tsn_root_keys)
add_library(tsn::root_keys ALIAS tsn_root_keys)
