# Host tests of the product firmware's services (pure C, no FreeRTOS).
set(APP ${CMAKE_SOURCE_DIR}/app)

add_library(app_services STATIC ${APP}/services/can_frames.c)
target_include_directories(app_services PUBLIC ${APP}/services ${APP}/generated)
target_compile_options(app_services PRIVATE ${HOST_FLAGS} ${RI_WARNINGS})

host_test(test_can_frames test_can_frames.c app_services)   # T-HOST-14
