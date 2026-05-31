# SPDX-License-Identifier: Apache-2.0
add_library(unity STATIC ${PROJECT_SOURCE_DIR}/third_party/unity/unity.c)
target_include_directories(unity PUBLIC ${PROJECT_SOURCE_DIR}/third_party/unity
                                        ${PROJECT_SOURCE_DIR}/third_party/fff)
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_DOUBLE UNITY_SUPPORT_64
                                        UNITY_INCLUDE_64)
target_compile_options(unity PRIVATE -w ${GW_HARDEN})

set(VECTORS ${CMAKE_CURRENT_SOURCE_DIR}/vectors)

function(gw_test name)
  add_executable(${name} ${name}.c ${ARGN})
  target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-missing-field-initializers
                         ${GW_HARDEN})
  target_compile_definitions(${name} PRIVATE VECTORS="${VECTORS}")
  target_link_options(${name} PRIVATE ${GW_LINK})
  target_link_libraries(${name} PRIVATE gw_core unity)
  add_test(NAME ${name} COMMAND ${name})
  # log to stderr, not into the build machine's journal as "gatewayd"
  set_tests_properties(${name} PROPERTIES ENVIRONMENT GW_LOG_STDERR=1)
endfunction()

gw_test(test_decode)
gw_test(test_telemetry)
gw_test(test_imgverify)
gw_test(test_updater fake_node.c)
gw_test(test_core)

# The generated table must match repo 3's contract at the pinned commit
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME gen_can_table_fresh
           COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/gen/gen_can_table.py --check
                   ${PROJECT_SOURCE_DIR}/third_party/node-contract/can_ids.yaml
                   ${PROJECT_SOURCE_DIR}/gen/can_table.c)
endif()
