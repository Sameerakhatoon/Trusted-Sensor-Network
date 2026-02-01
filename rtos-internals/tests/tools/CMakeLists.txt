# Python tool tests (pytest) and the generated-file drift check, run by ctest.
find_program(RI_PYTHON NAMES python3 HINTS $ENV{HOME}/embedded/.venv/bin NO_DEFAULT_PATH)
if(NOT RI_PYTHON)
  find_program(RI_PYTHON NAMES python3)
endif()

add_test(NAME pytest_tools
         COMMAND ${RI_PYTHON} -m pytest -q ${CMAKE_CURRENT_SOURCE_DIR}
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(pytest_tools PROPERTIES LABELS "host;tools" TIMEOUT 300)

add_test(NAME generated_drift   # T-SA-06
         COMMAND ${CMAKE_SOURCE_DIR}/tools/ci/check_generated.sh ${RI_PYTHON}
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(generated_drift PROPERTIES LABELS "host;tools")
