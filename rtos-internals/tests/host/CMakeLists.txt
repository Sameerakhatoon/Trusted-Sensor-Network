# Host unit tests (spec 7.1): Unity, the simulation port, ASan and UBSan,
# gcov instrumentation for the coverage gate (T-SA-04).

set(HOST_FLAGS -O0 -g -fno-omit-frame-pointer -fsanitize=address,undefined
               -fno-sanitize-recover=all --coverage)
set(HOST_LINK -fsanitize=address,undefined --coverage)

add_library(unity STATIC ${CMAKE_SOURCE_DIR}/third_party/unity/src/unity.c)
target_include_directories(unity PUBLIC ${CMAKE_SOURCE_DIR}/third_party/unity/src)
target_compile_options(unity PRIVATE ${HOST_FLAGS})

tk_kernel(tk_sim PORT sim OPTIONS ${HOST_FLAGS})

add_library(tk_test_util STATIC tk_test_util.c)
target_link_libraries(tk_test_util PUBLIC unity tk_sim)
target_include_directories(tk_test_util PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
                                           ${CMAKE_SOURCE_DIR}/kernel/tk
                                           ${CMAKE_SOURCE_DIR}/kernel/port/cm4f)
target_compile_options(tk_test_util PRIVATE ${HOST_FLAGS} ${RI_WARNINGS})

# host_test(<name> <source> [extra libs...])
function(host_test name src)
  add_executable(${name} ${src})
  target_link_libraries(${name} PRIVATE tk_test_util ${ARGN})
  target_compile_options(${name} PRIVATE ${HOST_FLAGS} -Wall -Wextra -Werror)
  target_link_options(${name} PRIVATE ${HOST_LINK})
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES LABELS "host" TIMEOUT 60)
endfunction()

host_test(test_sched test_sched.c)       # T-HOST-01, T-HOST-02
host_test(test_time test_time.c)         # T-HOST-03, T-HOST-09
host_test(test_sem test_sem.c)           # T-HOST-04
host_test(test_mutex test_mutex.c)       # T-HOST-05, T-HOST-06
host_test(test_queue test_queue.c)       # T-HOST-07
host_test(test_evt test_evt.c)           # T-HOST-08
host_test(test_stack test_stack.c)       # T-HOST-22
host_test(test_stats test_stats.c)       # TK-MEAS-01, 02, 04

add_subdirectory(app)
