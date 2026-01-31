# SPDX-License-Identifier: Apache-2.0
# The portable half of boot/: the boot decision, the boot core and the
# handoff checks. Built for the host tests and linked into the firmware.
add_library(tsn_bootcore STATIC boot_fsm.c boot_core.c handoff_check.c measure.c)
target_include_directories(tsn_bootcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tsn_bootcore PUBLIC tsn_bootstate_bl tsn_image tsn_layout tsn_transport)
tsn_first_party(tsn_bootcore)
