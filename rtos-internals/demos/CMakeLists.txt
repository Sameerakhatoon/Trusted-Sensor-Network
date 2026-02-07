# tk demos for the STM32F407G-DISC1 (run unchanged in Renode).
set(PORTABLE ${CMAKE_SOURCE_DIR}/tests/portable)

stm32_tk_image(tk_blinky SOURCES tk_blinky/blinky.c)
stm32_tk_image(tk_primitives SOURCES tk_primitives/main.c ${PORTABLE}/primitives.c)
stm32_tk_image(tk_inversion SOURCES tk_inversion/main.c tk_inversion/inversion.c
               DEFINES TK_TICK_HZ=10000u)

# Renode runs the board images (stage 1 of the emulator-first plan).
find_program(RENODE_TEST renode-test)
if(RENODE_TEST)
  add_test(NAME renode_tk_demos
           COMMAND ${CMAKE_SOURCE_DIR}/tools/ci/renode_test.sh ${CMAKE_BINARY_DIR}/renode-results
                   --variable BUILD:${CMAKE_BINARY_DIR}
                   ${CMAKE_SOURCE_DIR}/tests/renode/tk_demos.robot)
  set_tests_properties(renode_tk_demos PROPERTIES TIMEOUT 600 LABELS "renode")
endif()
