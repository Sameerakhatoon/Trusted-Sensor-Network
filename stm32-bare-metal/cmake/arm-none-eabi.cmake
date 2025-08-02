# SPDX-License-Identifier: Apache-2.0
#
# Toolchain file for the STM32F407 (Cortex-M4F) firmware build.
# The container image pins Arm GNU Toolchain 13.3.Rel1 (BM-BLD-01). The local
# machine may carry a different 13.x release; tools/toolversions.sh records the
# version used for every build so a HIL log can name it.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(BM_TOOLCHAIN_PREFIX "arm-none-eabi-" CACHE STRING "Cross toolchain prefix")

find_program(CMAKE_C_COMPILER   ${BM_TOOLCHAIN_PREFIX}gcc REQUIRED)
find_program(CMAKE_ASM_COMPILER ${BM_TOOLCHAIN_PREFIX}gcc REQUIRED)
find_program(CMAKE_OBJCOPY      ${BM_TOOLCHAIN_PREFIX}objcopy REQUIRED)
find_program(CMAKE_SIZE         ${BM_TOOLCHAIN_PREFIX}size REQUIRED)
find_program(CMAKE_NM           ${BM_TOOLCHAIN_PREFIX}nm REQUIRED)
find_program(CMAKE_READELF      ${BM_TOOLCHAIN_PREFIX}readelf REQUIRED)

set(BM_CPU_FLAGS "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")

set(CMAKE_C_FLAGS_INIT
    "${BM_CPU_FLAGS} -ffreestanding -fno-common -ffunction-sections -fdata-sections -fstack-usage -fno-builtin-printf")
set(CMAKE_ASM_FLAGS_INIT "${BM_CPU_FLAGS} -x assembler-with-cpp")
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "${BM_CPU_FLAGS} -nostartfiles --specs=nano.specs -Wl,--gc-sections -Wl,--build-id=sha1 -Wl,--print-memory-usage -Wl,--cref")

# -Og for debug, -Os for release, always full debug information (section 6.1).
set(CMAKE_C_FLAGS_DEBUG "-Og -g3" CACHE STRING "" FORCE)
set(CMAKE_C_FLAGS_RELEASE "-Os -g3" CACHE STRING "" FORCE)
set(CMAKE_C_FLAGS_MINSIZEREL "-Os -g3" CACHE STRING "" FORCE)
set(CMAKE_ASM_FLAGS_DEBUG "-g3" CACHE STRING "" FORCE)
set(CMAKE_ASM_FLAGS_RELEASE "-g3" CACHE STRING "" FORCE)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
