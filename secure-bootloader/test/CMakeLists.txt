# SPDX-License-Identifier: Apache-2.0
# Host tests: Unity unit tests, the FI-01 campaign driver, fuzz targets,
# and the shared library the Python tests load through ctypes.

set(TSN_TP ${CMAKE_SOURCE_DIR}/third_party)

add_library(unity STATIC ${TSN_TP}/unity/unity.c)
target_include_directories(unity PUBLIC ${TSN_TP}/unity)
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_DOUBLE=0)
if(TSN_SANITIZE)
  target_compile_options(unity PRIVATE -fsanitize=address,undefined)
endif()

add_library(tsn_testsupport STATIC
  support/flashsim.c support/imgbuild.c support/test_util.c)
target_include_directories(tsn_testsupport PUBLIC support)
target_link_libraries(tsn_testsupport PUBLIC tsn_bootstate_bl tsn_image tsn_crypto tsn_monocypher
                      tsn_transport)
target_compile_definitions(tsn_testsupport PUBLIC
  TSN_VECTOR_DIR="${CMAKE_SOURCE_DIR}/test/vectors")
tsn_first_party(tsn_testsupport)

# Every test executable is one ctest entry named after its file.
function(tsn_unit name)
  add_executable(${name} unit/${name}.c ${ARGN})
  target_link_libraries(${name} PRIVATE tsn_testsupport unity)
  tsn_first_party(${name})
  target_compile_options(${name} PRIVATE -Wno-missing-prototypes)
  target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

tsn_unit(test_transport_basic)
target_link_libraries(test_transport_basic PRIVATE tsn_transport)
tsn_unit(test_crypto)
tsn_unit(test_bootstate)
tsn_unit(test_otp)
tsn_unit(test_image)
tsn_unit(test_boot_fsm)
target_link_libraries(test_boot_fsm PRIVATE tsn_bootcore)

# FI-01 engine, shared by the quick ctest run and the full campaign.
add_library(tsn_fi01 STATIC fi/fi01.c)
target_include_directories(tsn_fi01 PUBLIC fi)
target_link_libraries(tsn_fi01 PUBLIC tsn_testsupport tsn_bootcore)
tsn_first_party(tsn_fi01)

tsn_unit(test_fi01_quick)
target_link_libraries(test_fi01_quick PRIVATE tsn_fi01)
set_tests_properties(test_fi01_quick PROPERTIES TIMEOUT 900)

add_executable(fi01_campaign fi/fi01_campaign.c)
target_link_libraries(fi01_campaign PRIVATE tsn_fi01)
tsn_first_party(fi01_campaign)
target_compile_options(fi01_campaign PRIVATE -O2)

# The same campaign with four records per metadata sector, so that one
# lifecycle crosses several compactions (the EM-05 build uses the same
# capacity). This is what catches a missing CONFIG carry-forward.
set(TSN_LIB ${CMAKE_SOURCE_DIR}/lib)
add_library(tsn_bootstate_cap4 STATIC ${TSN_LIB}/bootstate/bootstate.c ${TSN_LIB}/bootstate/otp_counter.c)
target_include_directories(tsn_bootstate_cap4 PUBLIC ${TSN_LIB}/bootstate)
target_link_libraries(tsn_bootstate_cap4 PUBLIC tsn_layout tsn_transport)
target_compile_definitions(tsn_bootstate_cap4 PUBLIC TSN_BOOTLOADER TSN_OTP_COUNTERS=1
  TSN_BS_RECORDS_PER_SECTOR=4u)
tsn_first_party(tsn_bootstate_cap4)
add_library(tsn_fi01_cap4 STATIC fi/fi01.c support/flashsim.c support/imgbuild.c
  support/test_util.c ${CMAKE_SOURCE_DIR}/boot/boot_fsm.c ${CMAKE_SOURCE_DIR}/boot/boot_core.c)
target_include_directories(tsn_fi01_cap4 PUBLIC fi support ${CMAKE_SOURCE_DIR}/boot)
target_link_libraries(tsn_fi01_cap4 PUBLIC tsn_bootstate_cap4 tsn_image tsn_crypto tsn_monocypher)
target_compile_definitions(tsn_fi01_cap4 PUBLIC TSN_FI_CAP4 TSN_VECTOR_DIR="${CMAKE_SOURCE_DIR}/test/vectors")
tsn_first_party(tsn_fi01_cap4)
add_executable(fi01_campaign_cap4 fi/fi01_campaign.c)
target_link_libraries(fi01_campaign_cap4 PRIVATE tsn_fi01_cap4)
tsn_first_party(fi01_campaign_cap4)
target_compile_options(fi01_campaign_cap4 PRIVATE -O2)
add_executable(test_fi01_cap4 unit/test_fi01_quick.c)
target_link_libraries(test_fi01_cap4 PRIVATE tsn_fi01_cap4 unity)
tsn_first_party(test_fi01_cap4)
target_compile_options(test_fi01_cap4 PRIVATE -Wno-missing-prototypes)
add_test(NAME test_fi01_cap4 COMMAND test_fi01_cap4)
set_tests_properties(test_fi01_cap4 PROPERTIES TIMEOUT 900)

# Fuzz targets (clang, -fsanitize=fuzzer); scripts/fuzz.sh runs them.
if(TSN_FUZZ)
  add_custom_target(fuzz_all)
  function(tsn_fuzz name)
    add_executable(${name} fuzz/${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_options(${name} PRIVATE -fsanitize=fuzzer,address,undefined -g)
    target_link_options(${name} PRIVATE -fsanitize=fuzzer,address,undefined)
    add_dependencies(fuzz_all ${name})
  endfunction()
  tsn_fuzz(fz01_image_parse tsn_image)
  tsn_fuzz(fz02_cobs_decode tsn_transport tsn_bootstate)
  tsn_fuzz(fz03_isotp tsn_transport)
  tsn_fuzz(fz04_uds tsn_uds tsn_testsupport)
endif()


include(host_targets.cmake)
