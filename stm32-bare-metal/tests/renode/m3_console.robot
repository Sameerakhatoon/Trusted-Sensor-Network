*** Settings ***
Test Timeout      3 minutes
Documentation     M3e: UART, DMA, framed protocol and tokenized logs in Renode (spec 7.3).
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Test Cases ***
RN-UART-01 10 KB Of Random Data Echoed Intact
    [Documentation]    BM-UART-02: reception through the DMA path (the re-armed fallback in Renode,
    ...                reported by STATS), every byte delivered once.
    ${n}=    Send Bytes And Expect Echo    10240    200
    Should Be Equal As Integers    ${n}    10240
    ${s}=    Get Stats
    Should Be Equal As Integers    ${s}[${1}][6]    0    rx_dropped

RN-UART-02 64 KB Burst Through The TX Ring
    [Documentation]    BM-UART-04: 65536 bytes leave in order through the 1 KB ring and DMA.
    ${r}=    Run On Target Test    uart_burst    00000100    timeout=30
    Burst Frames Should Be Complete    65536

RN-PROTO-01 Ping, Info, Stats And Test Run
    [Documentation]    BM-PROTO-04, BM-DIAG-02, BM-DIAG-03: one response per request with the
    ...                same seq and a status byte first; GET_INFO fields present.
    Proto Ping Should Succeed
    ${info}=    Get Info
    Should Be Equal    ${info}[reset_cause]    POR
    Should Be Equal    ${info}[clock]    HSE 168 MHz
    Should Be Equal As Integers    ${info}[info_version]    1
    ${s}=    Get Stats
    Should Be True    ${s}[${2}][0] >= 2
    ${r}=    Proto Request    0x7E
    Should Be Equal    ${r}[0]    UNSUPPORTED

RN-DMA-01 Memory To Memory And The Circular-Mode Gap
    [Documentation]    BM-DMA-01 to BM-DMA-04: DMA2 stream 1 copies 4 KB exactly; the CIRC/HTIE
    ...                read-back reports BM_ERR_HW on Renode 1.17's STM32DMA (expected, see
    ...                docs/emulator-vs-hardware.md); a CCM buffer is refused.
    ${r}=    Run On Target Test    dma_m2m
    Should Start With    ${r}    01
    ${c}=    Run On Target Test    dma_circ
    Should Be Equal    ${c}    f7
    Run On Target Test    dma_badaddr

RN-LOG-01 Tokenized Logs Decode Live And An ISR Flood Drops
    [Documentation]    BM-LOG-04, BM-LOG-06: LOG frames decode against the ELF by build ID;
    ...                logging from an interrupt faster than the UART drains drops and counts,
    ...                and never blocks (the PING afterwards still answers).
    ${lines}=    Collect Log Lines    ${AGENT}    0.5
    ${f}=    Run On Target Test    log_flood    timeout=5
    ${lines}=    Collect Log Lines    ${AGENT}    1.0
    Log Many    @{lines}
    Should Contain Match    ${lines}    *isr flood*
    ${dropped}=    Evaluate    int.from_bytes(bytes.fromhex('${f}')[4:8], 'little')
    Should Be True    ${dropped} > 0
    Proto Ping Should Succeed
