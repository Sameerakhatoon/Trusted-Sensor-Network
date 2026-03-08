*** Settings ***
Documentation     The tk demo images built for the STM32F407G-DISC1 run unchanged on
...               Renode's stm32f4_discovery-kit platform (M1e "the same image in
...               Renode", and the board-side runs of the primitives suite and the
...               inversion demo). Renode checks logic, not timing.
Suite Setup       Setup
Suite Teardown    Teardown
Test Teardown     Reset Emulation
Resource          ${RENODEKEYWORDS}

*** Variables ***
${PLATFORM}       @platforms/boards/stm32f4_discovery-kit.repl
${BUILD}          ${CURDIR}/../../build/stm32f407

*** Keywords ***
Start Image
    [Arguments]    ${elf}
    Execute Command    mach create "node"
    Execute Command    machine LoadPlatformDescription ${PLATFORM}
    Execute Command    sysbus LoadELF @${BUILD}/demos/${elf}
    Create Terminal Tester    sysbus.usart2    timeout=60
    Start Emulation

*** Test Cases ***
M1e tk_blinky: two tasks blink, trace pins and console
    Start Image    tk_blinky.elf
    Wait For Line On Uart    TEST tk_blinky
    Wait For Line On Uart    blinky t=1s
    Wait For Line On Uart    RESULT PASS tk_blinky

T-HIL-11 in emulation: tk_primitives on the board image
    Start Image    tk_primitives.elf
    Wait For Line On Uart    5 priority inheritance (got "lhPuHML"
    Wait For Line On Uart    RESULT PASS primitives suite

T-LA-04 in emulation: tk_inversion logic on the board image
    Start Image    tk_inversion.elf
    Wait For Line On Uart    inheritance on:
    Wait For Line On Uart    RESULT PASS tk_inversion    timeout=120

T-LA-03 in emulation: frt_inversion logic on the board image
    Start Image    frt_inversion.elf
    Wait For Line On Uart    inheritance on:
    Wait For Line On Uart    RESULT PASS frt_inversion    timeout=120

T-HIL-10 in emulation: tk_bench and frt_bench run on the board image
    Start Image    tk_bench.elf
    Wait For Line On Uart    BENCH tk
    Wait For Line On Uart    RESULT PASS bench
    Reset Emulation
    Start Image    frt_bench.elf
    Wait For Line On Uart    BENCH freertos
    Wait For Line On Uart    RESULT PASS bench
