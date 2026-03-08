# tk demos for the STM32F407G-DISC1 (run unchanged in Renode).
set(PORTABLE ${CMAKE_SOURCE_DIR}/tests/portable)

stm32_tk_image(tk_blinky SOURCES tk_blinky/blinky.c)
stm32_tk_image(tk_primitives SOURCES tk_primitives/main.c ${PORTABLE}/primitives.c)
stm32_tk_image(tk_inversion SOURCES tk_inversion/main.c tk_inversion/inversion.c
               DEFINES TK_TICK_HZ=10000u)

# TK-CMP-02 and TA-INV-01 on the board (T-HIL-10, T-LA-03): the same
# benchmark program on both kernels, and the inversion scenario on FreeRTOS.
stm32_tk_image(tk_bench SOURCES bench/bench.c tk_bench/bench_tk.c DEFINES TK_TICK_HZ=1000u)
target_include_directories(tk_bench PRIVATE bench)
stm32_frt_image(frt_bench SOURCES bench/bench.c frt_bench/bench_frt.c)
target_include_directories(frt_bench PRIVATE bench)
stm32_frt_image(frt_inversion SOURCES frt_inversion/inversion_frt.c DEFINES FRT_TICK_HZ=10000u)

# Renode runs the board images (stage 1 of the emulator-first plan).
find_program(RENODE_TEST renode-test)
if(RENODE_TEST)
  add_test(NAME renode_tk_demos
           COMMAND ${CMAKE_SOURCE_DIR}/tools/ci/renode_test.sh ${CMAKE_BINARY_DIR}/renode-results
                   --variable BUILD:${CMAKE_BINARY_DIR}
                   ${CMAKE_SOURCE_DIR}/tests/renode/tk_demos.robot)
  set_tests_properties(renode_tk_demos PROPERTIES TIMEOUT 600 LABELS "renode")
endif()

# T-RENODE-01 and following: the product image (app/) in Renode with repo 1's
# overlay platform, driven from pytest.
if(RENODE_TEST AND TARGET node_slotA)
  find_program(RI_PY3 python3 HINTS $ENV{HOME}/embedded/.venv/bin NO_DEFAULT_PATH)
  add_test(NAME renode_node
           COMMAND ${RI_PY3} -m pytest -q ${CMAKE_SOURCE_DIR}/tests/renode/test_node_renode.py
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(renode_node PROPERTIES TIMEOUT 900 LABELS "renode")
endif()
if(RENODE_TEST AND TARGET node_slotA)
  add_test(NAME renode_node_vcan
           COMMAND ${RI_PY3} -m pytest -q -rs ${CMAKE_SOURCE_DIR}/tests/renode/test_node_vcan.py
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(renode_node_vcan PROPERTIES TIMEOUT 600 LABELS "renode;vcan" RUN_SERIAL TRUE)
endif()
if(RENODE_TEST AND TARGET node_slotB_signed)
  # T-RENODE-03: needs repo 2's bootloader, built by tools/ci/repo2_boot.sh.
  add_test(NAME renode_node_update
           COMMAND ${RI_PY3} -m pytest -q -rs ${CMAKE_SOURCE_DIR}/tests/renode/test_node_update_renode.py
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(renode_node_update PROPERTIES TIMEOUT 1800 LABELS "renode")
endif()
