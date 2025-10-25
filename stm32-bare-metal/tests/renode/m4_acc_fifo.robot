*** Settings ***
Test Timeout      3 minutes
Documentation     M4f: LIS3DSH 400 Hz output and the FIFO watermark mode (BM-ACC-07) against the
...               model's 32-entry FIFO, filled at the ODR in virtual time
...               (tests/renode/models/BmLis3dsh.cs). TEST_RUN acc_fifo sets 400 Hz and the
...               watermark, counts the callbacks for a known virtual time, then puts data ready
...               at 100 Hz back.
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Keywords ***
Acc Fifo Run
    [Documentation]    TEST_RUN acc_fifo: watermark, run ms, hold-off ms. Returns the reply as a dict.
    [Arguments]    ${wtm}    ${run_ms}    ${hold_ms}=0    ${stop_s}=0
    ${args}=    Evaluate    bytes([${wtm}]).hex() + (${run_ms}).to_bytes(2, 'little').hex() + (${hold_ms}).to_bytes(2, 'little').hex() + (bytes([${stop_s}]).hex() if ${stop_s} else '')
    ${h}=    Run On Target Test    acc_fifo    ${args}    timeout=60
    ${r}=    Evaluate    (lambda b: {'calls': int.from_bytes(b[0:4], 'little'), 'samples': int.from_bytes(b[4:8], 'little'), 'nmin': b[8], 'nmax': b[9], 'ovrn': int.from_bytes(b[10:14], 'little'), 'ms': int.from_bytes(b[14:18], 'little'), 'stalls': int.from_bytes(b[18:22], 'little'), 'x': int.from_bytes(b[22:24], 'little', signed=True), 'y': int.from_bytes(b[24:26], 'little', signed=True), 'z': int.from_bytes(b[26:28], 'little', signed=True), 'after_samples': int.from_bytes(b[28:32], 'little') if len(b) >= 36 else 0, 'after_ms': int.from_bytes(b[32:36], 'little') if len(b) >= 36 else 0})(bytes.fromhex('${h}'))
    Log    ${r}
    RETURN    ${r}

*** Test Cases ***
RN-ACC-02 400 Hz FIFO Watermark Callbacks Follow The Output Data Rate
    [Documentation]    BM-ACC-07: init(400, 2) and enable_fifo(25) for 1000 ms of virtual time. Every
    ...                callback carries 25 samples, there is no overrun or stall, and the samples
    ...                delivered match 400 Hz over the measured time within one watermark (plus 2 for
    ...                the phase of the first sample). The converted values follow the model (5000
    ...                counts is 300 mg). Afterwards data ready at 100 Hz runs again, and a watermark
    ...                of 32 is refused with BADARG.
    Execute Command    sysbus.spi1.lis3dsh X 5000
    Execute Command    sysbus.spi1.lis3dsh Y -5000
    ${r}=    Acc Fifo Run    25    1000
    Should Be True    ${r}[ms] >= 1000    elapsed ${r}[ms]
    ${expected}=    Evaluate    ${r}[ms] * 400 // 1000
    Should Be True    abs(${r}[samples] - ${expected}) <= 27    samples ${r}[samples], expected ${expected} at 400 Hz
    ${per_call}=    Evaluate    ${r}[calls] * 25
    Should Be True    ${r}[samples] >= ${per_call}    samples ${r}[samples] for ${r}[calls] callbacks
    Should Be True    ${r}[calls] >= 15    callbacks ${r}[calls]
    Should Be True    ${r}[nmin] >= 25    smallest burst ${r}[nmin]
    Should Be True    ${r}[nmax] <= 26    largest burst ${r}[nmax]
    Should Be Equal As Integers    ${r}[ovrn]    0
    Should Be Equal As Integers    ${r}[stalls]    0
    Should Be Equal As Integers    ${r}[x]    300
    Should Be Equal As Integers    ${r}[y]    -300
    Should Be Equal As Integers    ${r}[z]    1000
    ${a0}=    Run On Target Test    acc_sample
    Sleep    1s
    ${a1}=    Run On Target Test    acc_sample
    ${n0}=    Evaluate    int.from_bytes(bytes.fromhex('${a0}')[0:4], 'little')
    ${n1}=    Evaluate    int.from_bytes(bytes.fromhex('${a1}')[0:4], 'little')
    Should Be True    ${n1} > ${n0}    data ready after the FIFO run: ${n0} then ${n1}
    Run On Target Test    acc_fifo    20e803    timeout=10    expect=BADARG

RN-ACC-03 Unserviced Watermark Overruns And Is Reported
    [Documentation]    BM-ACC-07: with EXTI0 masked for 200 ms after enable_fifo(25), the model's
    ...                FIFO fills (32 samples in 80 ms at 400 Hz) and overwrites its oldest entries.
    ...                The next watermark burst, from the pending EXTI0 or from the stall check,
    ...                reports overrun = 1 from FIFO_SRC OVRN_FIFO; since v0.9.6 the burst reads
    ...                the whole fill level (FSS, up to 31), and the callbacks continue once EXTI0
    ...                is enabled again.
    ${r}=    Acc Fifo Run    25    500    200
    Should Be True    ${r}[ovrn] >= 1    overrun callbacks ${r}[ovrn]
    Should Be True    ${r}[calls] >= 5    callbacks ${r}[calls]
    Should Be True    ${r}[nmin] >= 25    smallest burst ${r}[nmin]
    Should Be True    ${r}[nmax] <= 31    largest burst ${r}[nmax]
    ${o}=    Execute Command    sysbus.spi1.lis3dsh FifoOverruns
    Should Be True    ${o.strip()} >= 1    model overruns ${o}

RN-ACC-04 INT1 Held High Across A Stop Does Not Stall The FIFO
    [Documentation]    BM-ACC-07, BM-PWR-03: 400 Hz FIFO watermark 10, then a 1 s Stop with the
    ...                CAN and RTC sources. EXTI 0 is lent to CAN1 RX (PD0) for the Stop, so the
    ...                watermark edge on INT1 (PE0) is never seen while the FIFO fills to 32 and
    ...                overruns; INT1 stays high. On the way out bm_exti_restore replays the
    ...                latched INT1, and the handler drains the whole fill level until FIFO_SRC
    ...                drops below the watermark, so INT1 falls and the next edge comes. With a
    ...                watermark of 10 one watermark's worth would leave 22 samples, still above
    ...                it: before v0.9.6 INT1 stayed high and only the stall check (one burst
    ...                about every 75 ms) moved data. Over the second after the wake the samples
    ...                follow 400 Hz again.
    Execute Command    sysbus.gpioPortD OnGPIO 0 true
    ${r}=    Acc Fifo Run    10    1000    0    1
    Should Be True    ${r}[ovrn] >= 1    overrun reported after the Stop: ${r}[ovrn]
    Should Be True    ${r}[after_ms] >= 1000    run after the wake ${r}[after_ms] ms
    ${expected}=    Evaluate    ${r}[after_ms] * 400 // 1000
    Should Be True    ${r}[after_samples] >= ${expected} - 32    samples after the wake ${r}[after_samples], expected about ${expected}
    Should Be True    ${r}[nmin] >= 10    smallest burst ${r}[nmin]
    Should Be True    ${r}[stalls] <= 1    stall recoveries ${r}[stalls]

RN-ACC-05 400 Hz FIFO Without Overruns When Virtual Time Follows The Host
    [Documentation]    BM-ACC-07, repo 3 item E13: the same 400 Hz watermark run with
    ...                emulation SetGlobalAdvanceImmediately false, as repo 3's vcan launcher sets
    ...                it, so virtual time may not run ahead of the host. The model's samples come
    ...                from a LimitTimer on the machine's virtual clock; if that held, no overrun.
    [Setup]    NONE
    Execute Command    emulation SetGlobalAdvanceImmediately false
    Start Node And Connect
    Execute Command    sysbus.gpioPortD OnGPIO 0 true
    ${r}=    Acc Fifo Run    25    2000
    Log    E13 check: ${r}
    ${o}=    Execute Command    sysbus.spi1.lis3dsh FifoOverruns
    Log    model overruns ${o}
    Should Be Equal As Integers    ${r}[ovrn]    0
    Should Be Equal As Integers    ${o.strip()}    0
    ${expected}=    Evaluate    ${r}[ms] * 400 // 1000
    Should Be True    abs(${r}[samples] - ${expected}) <= 27    samples ${r}[samples], expected ${expected}
