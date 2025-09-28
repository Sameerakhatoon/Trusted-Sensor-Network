# SPDX-License-Identifier: Apache-2.0

# Shared bring-up and the release-safe command set.
add_library(bm_app STATIC common/bm_app.c common/bm_core_cmds.c)
target_include_directories(bm_app PUBLIC common)
target_compile_definitions(bm_app PRIVATE BM_VERSION_STRING="${BM_VERSION}")
target_link_libraries(bm_app PUBLIC bm::services bm::drivers)

bm_add_firmware(blinky
  SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/blinky/main.c
  LIBS bm::gpio bm::nvic bm::time)

set(_agent_src test_agent/main.c test_agent/test_cmds.c)
if(NOT BM_RELEASE)
  list(APPEND _agent_src test_agent/fault_inject.c test_agent/periph_cmds.c test_agent/bench_cmds.c)
endif()
list(TRANSFORM _agent_src PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
bm_add_firmware(test_agent SOURCES ${_agent_src} LIBS bm_app)
target_include_directories(test_agent PRIVATE test_agent)

bm_add_firmware(main_return SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/main_return/main.c)

# BLD-SIZE-02: the bootloader subset must fit 20 KB at -Os (BM-BLD-06). Only
# built in the -Os configurations; the linker fails on overflow.
if(CMAKE_BUILD_TYPE MATCHES "Release|MinSizeRel")
  bm_add_firmware(bl_subset
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/bl_subset/main.c
    FLASH_LENGTH 0x5000
    LIBS bm::uart bm::flash bm::crc bm::can bm::diag bm::gpio bm::time bm::nvic)
endif()
