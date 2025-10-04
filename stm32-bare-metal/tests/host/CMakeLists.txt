# SPDX-License-Identifier: Apache-2.0
#
# Host unit tests (spec section 7.2): Unity, the register and CPU fakes in
# tests/host/fake, ASan and UBSan, coverage. One executable per test file.

add_library(unity STATIC ${BM_ROOT_DIR}/third_party/unity/unity.c)
target_include_directories(unity PUBLIC ${BM_ROOT_DIR}/third_party/unity ${BM_ROOT_DIR}/third_party/fff)
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_DOUBLE UNITY_SUPPORT_64)
target_compile_options(unity PRIVATE -Wno-error -Wno-double-promotion)

find_package(Threads REQUIRED)

# bm_host_test(<name> SOURCES ... [LIBS ...])
function(bm_host_test name)
  cmake_parse_arguments(T "" "" "SOURCES;LIBS" ${ARGN})
  foreach(_s ${T_SOURCES})
    if(NOT EXISTS ${_s})
      message(WARNING "host test ${name}: ${_s} missing, skipped")
      return()
    endif()
  endforeach()
  add_executable(${name} ${T_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/support/test_support.c)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support)
  target_link_libraries(${name} PRIVATE unity ${T_LIBS} bm_bsp Threads::Threads)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 300
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1:abort_on_error=0;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
endfunction()

set(_t ${CMAKE_CURRENT_SOURCE_DIR})
bm_host_test(test_clock SOURCES ${_t}/test_clock.c)
bm_host_test(test_gpio SOURCES ${_t}/test_gpio.c LIBS bm_gpio)
bm_host_test(test_irq SOURCES ${_t}/test_irq.c LIBS bm_nvic bm_exti)
bm_host_test(test_time SOURCES ${_t}/test_time.c LIBS bm_time)
bm_host_test(test_dma SOURCES ${_t}/test_dma.c LIBS bm_dma)
bm_host_test(test_uart SOURCES ${_t}/test_uart.c LIBS bm_uart)
bm_host_test(test_ring SOURCES ${_t}/test_ring.c)
bm_host_test(test_cobs_crc SOURCES ${_t}/test_cobs_crc.c LIBS bm_proto bm_crc)
bm_host_test(test_proto SOURCES ${_t}/test_proto.c LIBS bm_proto)
bm_host_test(test_log SOURCES ${_t}/test_log.c LIBS bm_log)
bm_host_test(test_fault SOURCES ${_t}/test_fault.c LIBS bm_diag)
bm_host_test(test_fault_hook SOURCES ${_t}/test_fault_hook.c LIBS bm_diag)
bm_host_test(test_flash SOURCES ${_t}/test_flash.c LIBS bm_flash)
bm_host_test(test_mpu SOURCES ${_t}/test_mpu.c LIBS bm_mpu)
bm_host_test(test_heap SOURCES ${_t}/test_heap.c)
bm_host_test(test_spi SOURCES ${_t}/test_spi.c LIBS bm_spi)
bm_host_test(test_acc SOURCES ${_t}/test_acc.c LIBS bm_sensors)
bm_host_test(test_bme280 SOURCES ${_t}/test_bme280.c LIBS bm_sensors)
bm_host_test(test_i2c SOURCES ${_t}/test_i2c.c LIBS bm_i2c)
bm_host_test(test_can SOURCES ${_t}/test_can.c LIBS bm_can)
bm_host_test(test_tim_adc_wdg SOURCES ${_t}/test_tim_adc_wdg.c LIBS bm_tim bm_adc bm_wdg bm_supervise)
bm_host_test(test_rtc_pwr SOURCES ${_t}/test_rtc_pwr.c LIBS bm_rtc bm_pwr bm_diag)
bm_host_test(test_lsi_cal SOURCES ${_t}/test_lsi_cal.c LIBS bm_supervise bm_tim bm_wdg bm_rtc bm_diag)
bm_host_test(test_pvd SOURCES ${_t}/test_pvd.c LIBS bm_supervise bm_pwr bm_flash bm_log)
# The test agent's bench commands (apps/test_agent/bench_cmds.c) against the
# fakes; the test file stands in for the app-level symbols they use.
bm_host_test(test_bench_cmds SOURCES ${_t}/test_bench_cmds.c ${BM_ROOT_DIR}/apps/test_agent/bench_cmds.c
  LIBS bm_gpio bm_exti bm_dma bm_uart bm_log bm_i2c bm_can bm_tim bm_crc bm_flash bm_wdg bm_rtc bm_pwr
       bm_supervise bm_sensors bm_time bm_proto bm_diag bm_nvic bm_mpu)
if(TARGET test_bench_cmds)
  target_include_directories(test_bench_cmds PRIVATE ${BM_ROOT_DIR}/apps/test_agent ${BM_ROOT_DIR}/apps/common)
endif()

# UT-PROTO-03: fuzz smoke (100k inputs per run; tools/fuzz.sh N for more).
if(EXISTS ${_t}/fuzz_proto.c)
  add_executable(fuzz_proto ${_t}/fuzz_proto.c)
  target_link_libraries(fuzz_proto PRIVATE bm_proto bm_bsp)
  add_test(NAME fuzz_proto COMMAND fuzz_proto 100000)
endif()

# Python checks.
# Prefer the shared virtual environment next to the repos (pytest,
# pyelftools); fall back to the system Python.
find_program(BM_PYTHON NAMES python3 HINTS ${BM_ROOT_DIR}/../.venv/bin NO_DEFAULT_PATH)
if(NOT BM_PYTHON)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  set(BM_PYTHON ${Python3_EXECUTABLE})
endif()
foreach(_py test_tools.py check_irq_table.py check_tr_table.py)
  if(NOT EXISTS ${_t}/${_py})
    continue()
  endif()
  add_test(NAME ${_py} COMMAND ${BM_PYTHON} -m pytest -q ${_t}/${_py}
           WORKING_DIRECTORY ${BM_ROOT_DIR})
  set_tests_properties(${_py} PROPERTIES ENVIRONMENT "PYTHONPATH=${BM_ROOT_DIR}/tools/bmtool" TIMEOUT 300)
endforeach()
