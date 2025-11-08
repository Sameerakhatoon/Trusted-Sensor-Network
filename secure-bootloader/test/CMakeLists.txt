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
