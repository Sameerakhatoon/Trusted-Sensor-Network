# SPDX-License-Identifier: Apache-2.0
# Included from test/CMakeLists.txt.

# Shared-vector test against the committed dev root table.
tsn_unit(test_vectors)
target_link_libraries(test_vectors PRIVATE tsn_root_keys)
target_include_directories(test_vectors PRIVATE ${CMAKE_SOURCE_DIR}/boot)
target_compile_definitions(test_vectors PRIVATE TSN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Position-independent copy of the libraries for the Python tests (ctypes).
set(TSN_L ${CMAKE_SOURCE_DIR}/lib)
add_library(tsn_host SHARED support/hostlib.c
  ${TSN_L}/crypto/sha256.c ${TSN_L}/crypto/ed25519_port.c ${TSN_L}/transport/crc32.c
  ${TSN_L}/transport/cobs.c ${TSN_L}/image/tlv.c ${TSN_L}/image/keycert.c
  ${TSN_L}/image/hwid.c ${TSN_L}/image/verify.c ${TSN_L}/fih/fih.c
  ${TSN_L}/fih/fih_rand_weak.c ${TSN_TP}/monocypher/monocypher.c
  ${TSN_TP}/monocypher/optional/monocypher-ed25519.c)
target_include_directories(tsn_host PRIVATE ${TSN_L}/crypto ${TSN_L}/transport ${TSN_L}/image
  ${TSN_L}/fih ${TSN_L}/layout ${TSN_TP}/monocypher ${TSN_TP}/monocypher/optional)
target_compile_options(tsn_host PRIVATE -O2)
# Hidden symbols and -Bsymbolic: inside the Python process zlib already
# exports crc32(), and without these our internal calls bind to it
# (found as a segfault in test_differential.py).
set_target_properties(tsn_host PROPERTIES C_VISIBILITY_PRESET hidden)
target_link_options(tsn_host PRIVATE -Wl,-Bsymbolic)

tsn_unit(test_measure)
target_link_libraries(test_measure PRIVATE tsn_bootcore)

tsn_unit(test_isotp)
tsn_unit(test_uds)
target_link_libraries(test_uds PRIVATE tsn_uds)
add_executable(test_uds_sa unit/test_uds.c)
target_link_libraries(test_uds_sa PRIVATE tsn_uds_sa tsn_testsupport unity)
tsn_first_party(test_uds_sa)
target_compile_options(test_uds_sa PRIVATE -Wno-missing-prototypes)
add_test(NAME test_uds_sa COMMAND test_uds_sa)

tsn_unit(test_uart_link ${CMAKE_SOURCE_DIR}/lib/transport/uart_link.c)

# UT-40 and UT-41: the portable halves of boot/protect.c and boot/mpu_cfg.c
# (register access is under __arm__).
tsn_unit(test_protect ${CMAKE_SOURCE_DIR}/boot/protect.c ${CMAKE_SOURCE_DIR}/boot/mpu_cfg.c)
target_include_directories(test_protect PRIVATE ${CMAKE_SOURCE_DIR}/boot)
target_link_libraries(test_protect PRIVATE tsn_layout)
