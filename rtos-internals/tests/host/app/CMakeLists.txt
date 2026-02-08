# Host tests of the product firmware's services (pure C, no FreeRTOS).
set(APP ${CMAKE_SOURCE_DIR}/app)

add_library(app_services STATIC
  ${APP}/services/can_frames.c
  ${APP}/services/isotp.c
  ${APP}/services/uds.c
  ${APP}/services/upd.c
  ${APP}/services/upd_uds.c)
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
