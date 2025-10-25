*** Settings ***
Test Timeout      3 minutes
Documentation     M7e: IWDG reset, WWDG early wake-up record, RTC calendar and wake-up timer,
...               Sleep and Stop entry and wake (spec 7.3). Current, the LSI spread and
...               Standby retention are hardware tests.
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Test Cases ***
RN-WDG-01 IWDG Resets When The Supervisor Stops Refreshing
    [Documentation]    BM-WDG-01, BM-WDG-07: a 100 ms IWDG with the main checkpoint blocked resets
    ...                the machine; the next boot reports the IWDG cause through the RCC_CSR model.
    Clear Console Text
    Run On Target Test    iwdg    6400000001    timeout=10
    ${t}=    Device Should Have Reset    20
    Should Contain    ${t}    reset IWDG

FI-WDG-02 WWDG Early Wake-Up Records Where The Loop Hung
    [Documentation]    BM-WDG-05, BM-WDG-06 in emulation with tests/renode/models/BmStm32Wwdg.cs: the
    ...                main loop hangs, the early wake-up interrupt writes a WDG_EARLY record with the
    ...                PC of the loop, and the window watchdog resets.
    Run On Target Test    wwdg    timeout=10
    Clear Console Text
    Inject Fault    hang
    Device Should Have Reset    20
    Wait For Console Text    test_agent ready    20
    ${rec}=    Get Crash Record    0xFF
    Should Be Equal    ${rec}[reason_name]    WDG_EARLY
    ${txt}=    Decode Crash Record    0xFF    ${AGENT}
    Should Contain    ${txt}    bm_fi_inject

RN-RTC-01 Calendar Runs With Virtual Time
    [Documentation]    BM-RTC-03: the RTC was initialised at boot (2026-01-01) and the seconds
    ...                advance with virtual time. The wake-up timer is covered by RN-PWR-01.
    ${a}=    Run On Target Test    rtc
    Sleep    3s
    ${b}=    Run On Target Test    rtc
    ${s1}=    Evaluate    bytes.fromhex('${a}')[2] + 60 * bytes.fromhex('${a}')[1]
    ${s2}=    Evaluate    bytes.fromhex('${b}')[2] + 60 * bytes.fromhex('${b}')[1]
    Should Be True    ${s2} > ${s1}    seconds ${s1} then ${s2}
    ${year}=    Evaluate    int.from_bytes(bytes.fromhex('${b}')[3:5], 'little')
    Should Be Equal As Integers    ${year}    2026

RN-PWR-01 Sleep And Stop Enter WFI And Wake On The Right Interrupt
    [Documentation]    BM-PWR-01, BM-PWR-02, BM-RTC-06: Sleep returns on the next tick; Stop with
    ...                the RTC wake-up armed for 1 s returns with the RTC as the wake source and the
    ...                clock tree restored (SYSCLK back on the PLL).
    ${r}=    Proto Request    0x1A    0100
    Should Be Equal    ${r}[0]    OK
    ${r}=    Proto Request    0x1A    020101    timeout=20
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    01
    Register Should Be    0x40023808    0x0000000C    0x00000008

RN-PWR-02 Stop Wakes On The Accelerometer Motion Line
    [Documentation]    BM-PWR-03: Stop with only the accelerometer source armed. bm_pwr_stop routes
    ...                PE1 to EXTI 1 (rising) for the Stop; PE1 driven high from the monitor wakes
    ...                the core, the reply names the accelerometer (bit 1), and EXTI 1 is masked
    ...                again after the wake. The edge comes 200 ms after the request: the
    ...                LOWPOWER command re-enters Stop at most 1000 times while other interrupts
    ...                (the 100 Hz data ready) wake it, about 10 s of virtual time, which a lightly
    ...                loaded Renode can run through in under a second of wall time.
    Execute Command    sysbus.gpioPortE OnGPIO 1 false
    ${seq}=    Proto Send    0x1A    0202
    Sleep    200ms
    Execute Command    sysbus.gpioPortE OnGPIO 1 true
    ${r}=    Proto Wait Response    0x1A    ${seq}    timeout=20
    Execute Command    sysbus.gpioPortE OnGPIO 1 false
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    02
    Register Should Be    0x40013C00    0x0000000A    0x00000000

RN-PWR-03 Stop Wakes On The UART RX Line
    [Documentation]    BM-PWR-03: Stop with only the UART source armed. bm_pwr_stop routes PA3
    ...                (USART2 RX, left in its alternate function) to EXTI 3 on the falling edge
    ...                of a start bit: SYSCFG_EXTICR1 selects port A for line 3, EXTI 3 is unmasked
    ...                and falling-edge. PA3 is held at the idle level of a UART line, then pulled
    ...                low as a start bit would; the reply names the UART (bit 2) and EXTI 3 is
    ...                masked again after the wake. Until v0.9.6 the node had no SYSCFG and line 3
    ...                also followed PE3 (the accelerometer chip select), so no wake came
    ...                (differences 22 and 31); the SYSCFG model selects the port as silicon does.
    Execute Command    sysbus.gpioPortA OnGPIO 3 true
    ${seq}=    Proto Send    0x1A    0204
    Sleep    200ms
    Register Should Be    0x40013808    0x0000F000    0x00000000
    Register Should Be    0x40013C0C    0x00000008    0x00000008
    Register Should Be    0x40013C00    0x00000008    0x00000008
    Execute Command    sysbus.gpioPortA OnGPIO 3 false
    ${r}=    Proto Wait Response    0x1A    ${seq}    timeout=20
    Execute Command    sysbus.gpioPortA OnGPIO 3 true
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    04
    Register Should Be    0x40013C00    0x00000008    0x00000000

RN-PWR-04 Stop Lends EXTI 0 To CAN1 RX And Gives It Back
    [Documentation]    BM-PWR-03 (time-shared EXTI 0): Stop with only the CAN source armed. During
    ...                the Stop SYSCFG_EXTICR1 selects port D for line 0 and EXTI 0 is unmasked for
    ...                the falling edge of CAN1 RX (PD0) instead of the rising edge of the
    ...                accelerometer INT1 (PE0). PD0 is held at the recessive level, then pulled
    ...                low as a start of frame would; the reply names CAN (bit 5). Afterwards
    ...                line 0 selects port E again, rising-edge and unmasked for INT1, and the
    ...                accelerometer delivers samples. A latched INT1 is served once through the
    ...                NVIC, not SWIER (difference 32).
    Execute Command    sysbus.gpioPortD OnGPIO 0 true
    ${seq}=    Proto Send    0x1A    0220
    Sleep    200ms
    Register Should Be    0x40013808    0x0000000F    0x00000003
    Register Should Be    0x40013C0C    0x00000001    0x00000001
    Register Should Be    0x40013C08    0x00000001    0x00000000
    Register Should Be    0x40013C00    0x00000001    0x00000001
    Execute Command    sysbus.gpioPortD OnGPIO 0 false
    ${r}=    Proto Wait Response    0x1A    ${seq}    timeout=20
    Execute Command    sysbus.gpioPortD OnGPIO 0 true
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    20
    Register Should Be    0x40013808    0x0000000F    0x00000004
    Register Should Be    0x40013C08    0x00000001    0x00000001
    Register Should Be    0x40013C0C    0x00000001    0x00000000
    Register Should Be    0x40013C00    0x00000001    0x00000001
    ${a0}=    Run On Target Test    acc_sample
    Sleep    500ms
    ${a1}=    Run On Target Test    acc_sample
    ${n0}=    Evaluate    int.from_bytes(bytes.fromhex('${a0}')[0:4], 'little')
    ${n1}=    Evaluate    int.from_bytes(bytes.fromhex('${a1}')[0:4], 'little')
    Should Be True    ${n1} > ${n0}    data ready after the wake: ${n0} then ${n1}
