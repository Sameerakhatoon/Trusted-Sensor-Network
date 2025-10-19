*** Settings ***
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

RN-PWR-03 Stop Arms And Releases The UART RX Wake Line
    [Documentation]    BM-PWR-03: Stop with the UART and RTC sources armed. While the core is in
    ...                Stop, bm_pwr_stop has routed PA3 (USART2 RX, left in its alternate
    ...                function) to EXTI 3: EXTI 3 is unmasked and set for the falling edge of a
    ...                start bit (SYSCFG is not modelled, difference 22, so the port A selection
    ...                is checked by UT-PWR-04). Neither a level on PA3
    ...                nor one on EXTI input 3 driven from the monitor sets EXTI 3 pending in
    ...                Renode 1.17 (difference 31), so the RTC wake-up (1 s) ends the Stop; the
    ...                reply names the RTC (bit 0) and EXTI 3 is masked again after the wake.
    ...                HIL-PWR-03 (step 3) wakes the board with a real byte on PA3. PA3 is driven
    ...                high first, the idle level of a UART line: nothing drives it in Renode, and a
    ...                low RX line counts as a start bit under way (bm_pwr_stop wakes at once).
    Execute Command    sysbus.gpioPortA OnGPIO 3 true
    ${seq}=    Proto Send    0x1A    020501
    Sleep    200ms
    Register Should Be    0x40013C0C    0x00000008    0x00000008
    Register Should Be    0x40013C00    0x00000008    0x00000008
    ${r}=    Proto Wait Response    0x1A    ${seq}    timeout=20
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    01
    Register Should Be    0x40013C00    0x0000000A    0x00000000

RN-PWR-04 Stop Lends EXTI 0 To CAN1 RX And Gives It Back
    [Documentation]    BM-PWR-03 (time-shared EXTI 0): Stop with the CAN and RTC sources armed.
    ...                During the Stop EXTI 0 is unmasked for the falling edge of CAN1 RX (PD0)
    ...                instead of the rising edge of the accelerometer INT1 (PE0). A level driven
    ...                on PD0, in its CAN alternate function, does not reach EXTI 0 in Renode 1.17
    ...                (difference 31), so the RTC wake-up ends the Stop. Afterwards EXTI 0 is
    ...                rising-edge and unmasked again for INT1, and the main loop runs (the reply
    ...                arrives): a latched INT1 is served once through the NVIC, not SWIER, which
    ...                in Renode raised the interrupt without PR and stormed (difference 32).
    ...                SYSCFG is not modelled (difference 22), so the port selection itself is
    ...                checked by UT-PWR-05 and on the board by HIL-PWR-03 step 4
    ...                (test_hil_pwr_03_can_wake_on_time_shared_exti0). PD0 is driven high
    ...                first, the recessive level of a CAN bus: a dominant (low) RX line counts as a
    ...                frame under way and bm_pwr_stop would report CAN at once.
    Execute Command    sysbus.gpioPortD OnGPIO 0 true
    ${seq}=    Proto Send    0x1A    022102
    Sleep    200ms
    Register Should Be    0x40013C0C    0x00000001    0x00000001
    Register Should Be    0x40013C08    0x00000001    0x00000000
    Register Should Be    0x40013C00    0x00000001    0x00000001
    ${r}=    Proto Wait Response    0x1A    ${seq}    timeout=20
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    01
    Register Should Be    0x40013C08    0x00000001    0x00000001
    Register Should Be    0x40013C0C    0x00000001    0x00000000
    Register Should Be    0x40013C00    0x00000001    0x00000001
    ${r}=    Run On Target Test    acc_sample
    Log    acc_sample after the Stop ${r}
