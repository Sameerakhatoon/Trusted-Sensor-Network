*** Settings ***
Test Timeout      3 minutes
Documentation     M6e: TIM4 PWM registers, the ADC stub through DMA, and flash erase, program
...               and hardware-CRC verify on sector 11 (spec 7.3).
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Test Cases ***
RN-TIM-01 TIM4 PWM At 1 kHz And 25 Percent
    [Documentation]    BM-TIM-01, BM-TIM-02: from the 84 MHz APB1 timer clock, 1 kHz is PSC 1 and
    ...                ARR 41999 exactly; 25 percent is CCR1 10500; PWM mode 1 with preload on
    ...                every channel (CCMR1 0x6868 on silicon), ARPE and CEN set. Renode's timer
    ...                drops the OCxPE preload bits, so only the mode fields (0x6060) are compared.
    ${r}=    Proto Request    0x18    01e8030000fa00
    Should Be Equal    ${r}[0]    OK
    Register Should Be    0x40000828    0xFFFF    1
    Register Should Be    0x4000082C    0xFFFF    41999
    Register Should Be    0x40000834    0xFFFF    10500
    Register Should Be    0x40000818    0x7070    0x6060
    Register Should Be    0x40000800    0x81    0x81

RN-ADC-01 Scan Order, DMA Delivery, Sequence Numbers And Conversions
    [Documentation]    BM-ADC-01 to BM-ADC-03, BM-ADC-07 against tests/renode/models/BmStm32F4Adc.cs:
    ...                IN16, IN17, IN1 in that order, 480/480/84-cycle sampling, ADCPRE /4, results
    ...                by DMA2 stream 4 with increasing sequence numbers; VDDA from VREFINT_CAL is
    ...                3300 mV and the temperature 24.2 degC with the calibration words the models
    ...                file writes; a new channel value shows in the next scans.
    ${r}=    Proto Request    0x16    ${EMPTY}    timeout=10
    Sleep    1s
    ${r}=    Proto Request    0x16    ${EMPTY}    timeout=10
    Should Be Equal    ${r}[0]    OK
    ${b}=    Evaluate    bytes.fromhex('${r}[1]')
    ${seq}=    Evaluate    int.from_bytes($b[0:4], 'little')
    ${temp}=    Evaluate    int.from_bytes($b[4:6], 'little', signed=True)
    ${vdda}=    Evaluate    int.from_bytes($b[6:8], 'little')
    ${ext}=    Evaluate    int.from_bytes($b[8:10], 'little')
    ${raw}=    Evaluate    [int.from_bytes($b[10+2*i:12+2*i], 'little') for i in range(3)]
    Should Be True    ${seq} >= 2    sequence ${seq}
    Should Be Equal    ${raw}    ${{[940, 1489, 2048]}}
    Should Be Equal As Integers    ${vdda}    3300
    Should Be Equal As Integers    ${temp}    242
    Should Be Equal As Integers    ${ext}    1650
    Register Should Be    0x40012008    0x30000301    0x10000301
    Register Should Be    0x4001200C    0x00FC0000    0x00FC0000
    Register Should Be    0x40012304    0x00830000    0x00810000
    Execute Command    sysbus.adc1 SetChannelValue 1 4095
    Sleep    1s
    ${r2}=    Proto Request    0x16    ${EMPTY}    timeout=10
    ${b2}=    Evaluate    bytes.fromhex('${r2}[1]')
    ${ext2}=    Evaluate    int.from_bytes($b2[8:10], 'little')
    ${seq2}=    Evaluate    int.from_bytes($b2[0:4], 'little')
    Should Be Equal As Integers    ${ext2}    3300
    Should Be True    ${seq2} > ${seq}

RN-FLASH-01 Erase, Program, Verify And Lock On Sector 11
    [Documentation]    BM-FLASH-01, BM-FLASH-03, BM-FLASH-04, BM-FLASH-08, BM-FLASH-09: unlock, erase
    ...                sector 11, program 256 words with per-word read-back, verify with the
    ...                hardware CRC against CRC-32/MPEG-2 computed on the host, LOCK set afterwards.
    ...                Erase timing is not modelled (it is instant); HIL-FLASH-01 measures it.
    ${r}=    Proto Request    0x17    01    timeout=20
    Should Be Equal    ${r}[0]    OK
    ${r}=    Proto Request    0x17    04
    Should Be Equal    ${r}[1]    01
    ${r}=    Proto Request    0x17    020001    timeout=20
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    00010000
    ${r}=    Proto Request    0x17    030001
    Should Be Equal    ${r}[0]    OK
    ${want}=    Evaluate    __import__('bmtool.framing', fromlist=['x']).crc32_mpeg2(b''.join((0xA5000000 | i).to_bytes(4, 'big') for i in range(256))).to_bytes(4, 'little').hex()
    Should Be Equal    ${r}[1]    ${want}
    Register Should Be    0x40023C10    0x80000000    0x80000000
    ${w}=    Read Word    0x080E0010
    Should Be Equal As Integers    ${w}    0xA5000004
