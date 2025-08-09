# SPDX-License-Identifier: Apache-2.0

bm_add_firmware(blinky
  SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/blinky/main.c
  LIBS bm::gpio bm::nvic bm::time)
