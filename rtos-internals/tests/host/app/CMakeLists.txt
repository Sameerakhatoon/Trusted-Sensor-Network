# Host tests of the product firmware's services (pure C, no FreeRTOS).
set(APP ${CMAKE_SOURCE_DIR}/app)

add_library(app_services STATIC
  ${APP}/services/can_frames.c
  ${APP}/services/isotp.c
  ${APP}/services/uds.c
  ${APP}/services/upd.c
  ${APP}/services/upd_uds.c
  ${APP}/services/supervise.c
  ${APP}/services/evlog.c
  ${APP}/services/crash_ext.c
  ${APP}/services/sensors.c
  ${APP}/services/boot_share.c
  ${APP}/services/boot_dids.c
  ${APP}/services/quiet.c)
target_link_libraries(app_services PUBLIC m)
target_include_directories(app_services PUBLIC ${APP}/services ${APP}/generated)
target_compile_options(app_services PRIVATE ${HOST_FLAGS} ${RI_WARNINGS})

add_library(app_fakes STATIC fakes.c)
target_link_libraries(app_fakes PUBLIC app_services)
target_compile_options(app_fakes PRIVATE ${HOST_FLAGS})

host_test(test_can_frames test_can_frames.c app_services)   # T-HOST-14
host_test(test_isotp test_isotp.c app_services)             # T-HOST-11
host_test(test_uds_upd test_uds_upd.c app_fakes)            # T-HOST-12, T-HOST-13
host_test(test_uds_fuzz test_uds_fuzz.c app_fakes)          # T-FI-10 (host)
set_tests_properties(test_uds_fuzz PROPERTIES TIMEOUT 600)
host_test(test_supervise test_supervise.c app_services)     # T-HOST-17, 19, 20, 23
host_test(test_evlog test_evlog.c app_services)             # T-HOST-18
host_test(test_sensors test_sensors.c app_services)         # T-HOST-15, 16, 21
host_test(test_boot_share test_boot_share.c app_services)   # reset cause under the bootloader
host_test(test_boot_dids test_boot_dids.c app_services)     # 0xFD01, 0xFD02, 0xFD10 mirrors
host_test(test_quiet test_quiet.c app_fakes)               # FW-PWR-05 quiet mode, RID 0xFF02
set_tests_properties(test_evlog PROPERTIES FIXTURES_SETUP evlog_stream)

# T-HOST-18: the C encoder's stream decoded by the Python decoder.
find_program(RI_PY python3 HINTS $ENV{HOME}/embedded/.venv/bin NO_DEFAULT_PATH)
add_test(NAME logdec_roundtrip
         COMMAND ${RI_PY} ${CMAKE_SOURCE_DIR}/tools/logdec/logdec.py evlog_stream.bin)
set_tests_properties(logdec_roundtrip PROPERTIES FIXTURES_REQUIRED evlog_stream LABELS "host"
  PASS_REGULAR_EXPRESSION "1.500 INFO  task 0 BOOT: boot, reset cause 2, version 01020300.*2.750 ERROR task 3 DEADLINE_MISS: task 3 missed its deadline, response 12 ms.*4.000 ERROR task 4 CAN_BUSOFF.*1 damaged frames skipped")
host_test(test_uds_security test_uds_security.c app_fakes)
target_sources(test_uds_security PRIVATE ${APP}/services/uds.c)
target_include_directories(test_uds_security PRIVATE ${APP}/services ${APP}/generated)
target_compile_definitions(test_uds_security PRIVATE UDS_ENABLE_SECURITY=1)
