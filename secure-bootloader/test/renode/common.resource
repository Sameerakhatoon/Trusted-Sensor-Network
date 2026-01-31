*** Settings ***
Documentation     Shared setup for the secure-bootloader Renode suites (spec s7.3).
...               The node runs the bootloader ELF exactly as built for the board, with
...               signed TSN1 images loaded at the slot bases, on Renode's STM32F4
...               Discovery platform plus repo 1's overlay and this repo's models.

*** Variables ***
${ROOT}           ${CURDIR}/../..
${FW}             ${ROOT}/build/fw-dev/firmware
${BM}             ${ROOT}/build/fw-dev/_deps/stm32_bare_metal-src
${BM_OVERLAY}     ${BM}/tests/renode/bm-overlay.repl
${BM_MODELS}      ${BM}/tests/renode/models/bm_models.resc
${TSN_RENODE}     ${ROOT}/tools/renode
${BOOTLOADER}     ${FW}/bootloader.elf
${SLOT_A}         0x08020000
${SLOT_B}         0x08080000
${GOLDEN}         0x080E0000

*** Keywords ***
Create Node
    [Arguments]    ${name}=node    ${tester}=True
    Execute Command    mach create "${name}"
    Execute Command    machine LoadPlatformDescription @${BM_OVERLAY}
    # This repo's models (tools/renode): system memory with OTP, UID and the
    # flash size register; an ADC stub for the VREFINT voltage gate. The stock
    # rom1 (plain memory over all of system memory) is replaced: below
    # 0x1FFF7800 is ST's ROM bootloader, which these tests never run.
    Execute Command    sysbus Unregister sysbus.rom1
    Execute Command    machine LoadPlatformDescriptionFromString "sysmem: Python.PythonPeripheral @ sysbus 0x1FFF7800 { size: 0x240; initable: true; filename: \\"${TSN_RENODE}/sysmem.py\\" }"
    Execute Command    machine LoadPlatformDescriptionFromString "adc1: Python.PythonPeripheral @ sysbus 0x40012000 { size: 0x400; initable: true; filename: \\"${TSN_RENODE}/adc_stub.py\\" }"
    Execute Command    include @${BM_MODELS}
    Execute Command    include @${TSN_RENODE}/reset_macro.resc
    # Renode's flash controller erases too little of sectors 4 and 5
    # (docs/emulator-vs-hardware.md); this hook erases the rest.
    Execute Command    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x10 "import sys; sys.path.insert(0, '${TSN_RENODE}'); import flash_erase_fix; value = flash_erase_fix.cr_write(value)"
    Execute Command    sysbus LoadELF @${BOOTLOADER}
    Execute Command    cpu VectorTableOffset 0x08000000
    IF    ${tester}
        Create Terminal Tester    sysbus.usart2    timeout=20    defaultPauseEmulation=true
    END

Load Image
    [Arguments]    ${file}    ${addr}
    Execute Command    sysbus LoadBinary @${FW}/${file} ${addr}

Corrupt Byte
    [Arguments]    ${addr}
    ${v}=    Execute Command    sysbus ReadByte ${addr}
    ${v}=    Evaluate    (int(${v.strip()}) ^ 0x10) & 0xFF
    Execute Command    sysbus WriteByte ${addr} ${v}

Reset Node
    Execute Command    machine Reset

Read Word
    [Arguments]    ${addr}
    ${v}=    Execute Command    sysbus ReadDoubleWord ${addr}
    ${v}=    Convert To Integer    ${v.strip()}
    RETURN    ${v}

Wait For App
    [Arguments]    ${pattern}    ${timeout}=20
    ${r}=    Wait For Line On Uart    ${pattern}    timeout=${timeout}    treatAsRegex=true
    RETURN    ${r.Line}
