# RV32IMAC machine mode on QEMU virt, built with the riscv64 multilib compiler.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
set(CMAKE_C_COMPILER riscv64-unknown-elf-gcc)
set(CMAKE_ASM_COMPILER riscv64-unknown-elf-gcc)
set(CMAKE_OBJDUMP riscv64-unknown-elf-objdump CACHE FILEPATH "")
set(CMAKE_SIZE riscv64-unknown-elf-size CACHE FILEPATH "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(RI_CPU_FLAGS "-march=rv32imac_zicsr -mabi=ilp32 -mcmodel=medany")
set(CMAKE_C_FLAGS_INIT "${RI_CPU_FLAGS} -ffunction-sections -fdata-sections -ffreestanding -g3")
set(CMAKE_ASM_FLAGS_INIT "${RI_CPU_FLAGS} -g3")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${RI_CPU_FLAGS} -nostdlib -nostartfiles -Wl,--gc-sections")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
