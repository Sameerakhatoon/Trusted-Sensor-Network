*** Settings ***
Test Timeout      3 minutes
Documentation     M1e: reset to main, clocks, memory map, GPIO, time base (spec 7.3).
Resource          common.resource
Test Teardown     Stop Node

*** Test Cases ***
RN-BOOT-01 Boot Banner, FPU Enabled And Main Return Resets
    [Documentation]    BM-STA-03, BM-STA-04, BM-FPU-01, BLD-ID-01: banner with version and
    ...                build ID within 1 s of virtual time; CPACR grants CP10/CP11; an image
    ...                whose main returns records MAIN_RETURNED in BKP4R and resets.
    Create Node
    Wait For Line On Uart    stm32-bare-metal    timeout=1
    ${cpacr}=    Read Word    0xE000ED88
    ${cp}=    Evaluate    (${cpacr} >> 20) & 0xF
    Should Be Equal As Integers    ${cp}    15
    Reset Emulation
    Execute Command    mach create "ret"
    Execute Command    machine LoadPlatformDescription @${OVERLAY}
    Execute Command    sysbus LoadELF @${ROOT}/build/fw-debug/apps/main_return.elf
    Execute Command    emulation RunFor "0.05"
    # RTC_BKP4R = marker 0xB5 << 24 | MAIN_RETURNED (4)
    Register Should Be    0x40002860    0xFFFFFFFF    0xB5000004

RN-BOOT-01 Build ID In The Banner Matches The ELF
    [Documentation]    BLD-ID-01: the build ID read at run time equals readelf -n.
    Start Node And Connect
    ${info}=    Get Info
    ${elf_id}=    Evaluate    __import__('bmtool.crash', fromlist=['x']).elf_build_id(r'${AGENT}')
    Should Be Equal    ${info}[build_id]    ${elf_id}

RN-CLK-01 Clock Tree Registers After Init
    [Documentation]    BM-CLK-01 to BM-CLK-03: PLL M=4 N=168 P=2 Q=7 from HSE, SYSCLK=PLL,
    ...                AHB /1, APB1 /4, APB2 /2, flash latency 5 (the Renode flash model keeps
    ...                only LATENCY; cache bits are checked on hardware, HIL-CLK-01).
    Create Node
    Wait For Line On Uart    stm32-bare-metal    timeout=1
    Register Should Be    0x40023804    0x0F437FFF    0x07402A04
    Register Should Be    0x40023808    0x0000FCFF    0x0000940A
    Register Should Be    0x40023800    0x03030000    0x03030000
    Register Should Be    0x40023C00    0x00000007    5

RN-MEM-01 Linker Symbols And Stack Painting
    [Documentation]    BM-MEM-01, BM-MEM-02, BM-MEM-06, BM-STA-03: stack at the top of CCM,
    ...                256-byte guard below an 8 KB stack, .ramfunc 1 KB aligned in SRAM1,
    ...                stack painted with 0xA5A5A5A5, vector table at 0x08000000.
    Create Node
    Wait For Line On Uart    stm32-bare-metal    timeout=1
    ${top}=    Symbol Address    __stack_top
    Should Be Equal As Integers    ${top}    0x10010000
    ${limit}=    Symbol Address    __stack_limit
    Should Be Equal As Integers    ${limit}    0x1000E000
    ${guard}=    Symbol Address    __stack_guard
    Should Be Equal As Integers    ${guard}    0x1000DF00
    ${rf}=    Symbol Address    __ramfunc_start
    Should Be Equal As Integers    ${rf}    0x20000000
    ${vec}=    Symbol Address    g_bm_vectors
    Should Be Equal As Integers    ${vec}    0x08000000
    Register Should Be    ${limit}    0xFFFFFFFF    0xA5A5A5A5
    Register Should Be    0xE000ED08    0xFFFFFFFF    0x08000000

RN-GPIO-01 Unused Pins Analog And LCKR Lock
    [Documentation]    BM-GPIO-03, BM-GPIO-04: port C has no used pins, so every MODER field is
    ...                analog (11); the LCKR key sequence locks PE10 and LCKK reads back set.
    Start Node And Connect
    Register Should Be    0x40020800    0xFFFFFFFF    0xFFFFFFFF
    ${r}=    Run On Target Test    gpio_lock
    Should Start With    ${r}    00

RN-TIME-01 SysTick Ticks 1000 Times Per Virtual Second
    [Documentation]    BM-TIME-01: 1 kHz tick from HCLK at 168 MHz.
    Create Node
    Execute Command    emulation RunFor "0.2"
    ${addr}=    Symbol Address    g_bm_time_ms
    ${t0}=    Read Word    ${addr}
    Execute Command    emulation RunFor "1"
    ${t1}=    Read Word    ${addr}
    ${d}=    Evaluate    ${t1} - ${t0}
    Should Be True    999 <= ${d} <= 1001    ticks in one virtual second: ${d}
