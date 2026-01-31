# SPDX-License-Identifier: Apache-2.0
# Arm GNU toolchain for the STM32F407 (Cortex-M4). Pinned version: see
# docs/toolchain.md (arm-none-eabi-gcc 13.2.rel1 on the development machine
# and in CI). The bootloader is built with -mfloat-abi=soft: it never
# touches the FPU, so CONTROL.FPCA stays 0 at the handoff (spec s6.4.3).
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_OBJCOPY arm-none-eabi-objcopy)
set(CMAKE_OBJDUMP arm-none-eabi-objdump)
set(CMAKE_SIZE arm-none-eabi-size)

set(TSN_CPU_FLAGS "-mcpu=cortex-m4 -mthumb -mfloat-abi=soft")
set(CMAKE_C_FLAGS_INIT "${TSN_CPU_FLAGS} -ffunction-sections -fdata-sections -fno-common -g3")
set(CMAKE_ASM_FLAGS_INIT "${TSN_CPU_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "${TSN_CPU_FLAGS} -nostartfiles -Wl,--gc-sections -Wl,--build-id=sha1 --specs=nano.specs --specs=nosys.specs")
if(NOT TSN_OPT_LEVEL)
  set(TSN_OPT_LEVEL "-Os")
endif()
set(CMAKE_C_FLAGS_MINSIZEREL "${TSN_OPT_LEVEL}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
