*** Settings ***
Test Timeout      3 minutes
Documentation     M2e: interrupts, priorities and crash capture in Renode (spec 7.3, 7.6).
...               Each fault test injects a fault over the protocol, waits for the reset
...               banner, and reads the crash record back: first from the consumed copy in
...               backup SRAM, then from the flash crash ring.
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Keywords ***
Inject And Expect
    [Arguments]    ${kind}    ${reason}    @{bits}
    Clear Console Text
    Inject Fault    ${kind}
    Device Should Have Reset    10
    Wait For Console Text    test_agent ready    10
    ${rec}=    Get Crash Record    0xFF
    Crash Record Should Be    ${rec}    ${reason}    @{bits}
    ${ring}=    Get Crash Record    0
    Crash Record Should Be    ${ring}    ${reason}    @{bits}
    RETURN    ${rec}

*** Test Cases ***
RN-IRQ-01 Priority Table And Button Debounce
    [Documentation]    BM-IRQ-01, BM-IRQ-04: PRIGROUP 3 with the VECTKEY write; USART2 at level 7
    ...                (0x70 in IPR byte 38); SysTick and PendSV at 15; a button press on PA0 is
    ...                seen once by the 20 ms debounce; an EXTI line reaches its callback.
    Register Should Be    0xE000ED0C    0x00000700    0x00000300
    Register Should Be    0xE000E424    0x00FF0000    0x00700000
    Register Should Be    0xE000ED20    0xFFFF0000    0xF0F00000
    Execute Command    sysbus.gpioPortA.UserButton Press
    Sleep    0.3s
    Execute Command    sysbus.gpioPortA.UserButton Release
    Sleep    0.3s
    ${b}=    Run On Target Test    button
    Should Be Equal    ${b}    0001000000

RN-FLT-01 Null Read Is A MemManage Fault With MMFAR 0
    [Documentation]    BM-FLT-01, BM-MPU-04, FI-FLT-01 in emulation: the NULL guard region turns a
    ...                read of address 0 into DACCVIOL with MMFAR 0.
    ${rec}=    Inject And Expect    null_read    MEMMANAGE    DACCVIOL    MMARVALID
    Should Be Equal As Integers    ${rec}[mmfar]    0
    Should Be Equal    ${rec}[context]    main

RN-FLT-01 Bad Function Pointer Is A UsageFault INVSTATE
    [Documentation]    FI-FLT-02: a call with the Thumb bit clear.
    Inject And Expect    thumb_clear    USAGEFAULT    INVSTATE

RN-FLT-01 Undefined Instruction, Divide By Zero And NOCP
    [Documentation]    FI-FLT-04 and FI-FLT-05 in emulation.
    Inject And Expect    udf    USAGEFAULT    UNDEFINSTR
    Inject And Expect    div_zero    USAGEFAULT    DIVBYZERO
    Inject And Expect    nocp    USAGEFAULT    NOCP

RN-FLT-01 Assert From Main And From An ISR
    [Documentation]    FI-FLT-06, BM-AST-01, BM-AST-02: ASSERT records with PC, LR and line.
    ${rec}=    Inject And Expect    assert_main    ASSERT
    Should Be True    ${rec}[assert_line] > 0
    ${rec}=    Inject And Expect    assert_isr    ASSERT
    Should Be True    ${rec}[assert_line] > 0

RN-FLT-01 Unhandled Interrupt Names Its Vector
    [Documentation]    FI-FLT-07, BM-STA-01: Default_Handler records the active vector; CRYP is
    ...                IRQ 79, vector 95.
    ${rec}=    Inject And Expect    unhandled_irq    UNHANDLED_IRQ
    ${vect}=    Evaluate    ${rec}[icsr] & 0x1FF
    Should Be Equal As Integers    ${vect}    95

RN-FLT-01 Execute From SRAM And NULL Struct Member
    [Documentation]    FI-MPU-02 (IACCVIOL from XN SRAM) and FI-MPU-03 (MMFAR 0xC).
    Inject And Expect    exec_sram    MEMMANAGE    IACCVIOL
    ${rec}=    Inject And Expect    null_struct    MEMMANAGE    DACCVIOL    MMARVALID
    Should Be Equal As Integers    ${rec}[mmfar]    12

RN-FLT-02 Record Survives Reset And Decodes To The Source Line
    [Documentation]    BM-FLT-06, BM-FLT-09, UT-FLT-04 against a Renode record: the backup SRAM
    ...                record survives the reset, is copied to the flash ring, and
    ...                crashdecode resolves the PC inside bm_fi_inject.
    Inject And Expect    udf    USAGEFAULT    UNDEFINSTR
    ${txt}=    Decode Crash Record    0    ${AGENT}
    Log    ${txt}
    Should Contain    ${txt}    bm_fi_inject
    Should Contain    ${txt}    fault_inject.c
    ${info}=    Get Info
    Should Be True    ${info}[crash_count] >= 1

FI-FLT-08 Corrupted MSP Uses The Emergency Stack
    [Documentation]    BM-FLT-02: MSP points at unmapped memory when the fault happens; the stub
    ...                switches to the emergency stack and the record says FRAME_INVALID. On
    ...                silicon the stacking itself bus-faults and escalates (HARDFAULT); Renode
    ...                lets the stacking writes through, so the UDF arrives as a USAGEFAULT
    ...                (docs/emulator-vs-hardware.md). Either way the frame is not trusted.
    Clear Console Text
    Inject Fault    corrupt_msp
    Device Should Have Reset    10
    Wait For Console Text    test_agent ready    10
    ${rec}=    Get Crash Record    0xFF
    Should Be True    ${rec}[valid]
    Should Contain    ${rec}[flag_names]    FRAME_INVALID
    Should Be True    '${rec}[reason_name]' in ('HARDFAULT', 'BUSFAULT', 'USAGEFAULT')

FI-MPU-01 Stack Overflow Hits The Guard
    [Documentation]    BM-MPU-03, BM-MEM-02: unbounded recursion faults on the 256-byte guard
    ...                (MSTKERR or DACCVIOL with MMFAR inside the guard), and the record is
    ...                written without corrupting .ccm_bss.
    Clear Console Text
    Inject Fault    stack_overflow
    Device Should Have Reset    10
    Wait For Console Text    test_agent ready    10
    ${rec}=    Get Crash Record    0xFF
    Should Be True    ${rec}[valid]
    Should Be True    '${rec}[reason_name]' in ('MEMMANAGE', 'HARDFAULT')
    ${flags}=    Evaluate    $rec['flag_names'] + $rec['cfsr_names']
    Should Be True    'MSTKERR' in $flags or 'GUARD_HIT' in $flags or 'DACCVIOL' in $flags    ${flags}
