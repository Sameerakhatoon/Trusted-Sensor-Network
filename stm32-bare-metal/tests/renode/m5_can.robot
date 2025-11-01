*** Settings ***
Test Timeout      6 minutes
Documentation     M5e: bxCAN on Renode's STMCAN model (spec 7.3). Error confinement, bus-off
...               and bit timing are not modelled by Renode; they are hardware tests.
Resource          common.resource

*** Variables ***
${PORT_B}         34562

*** Keywords ***
Two Nodes On A CAN Hub
    Execute Command    include @${TYPES}
    Execute Command    emulation CreateCANHub "canHub"
    Create Node    ${AGENT}    ${UART_PORT}    nodeA
    Execute Command    connector Connect sysbus.can1 canHub
    Create Node    ${AGENT}    ${PORT_B}    nodeB
    Execute Command    connector Connect sysbus.can1 canHub
    Start Emulation

*** Test Cases ***
RN-CAN-01 Silent Loopback Self-Test Through The Filter Banks
    [Documentation]    BM-CAN-01, BM-CAN-06, BM-CAN-10: init and leave-init complete, standard and
    ...                extended data and remote frames pass through four filter banks and come
    ...                back in silent loopback. The reply carries the count received correctly and
    ...                the filter match index of each; Renode's STMCAN reports index 0 for every
    ...                frame, so the indices are checked on hardware (HIL-CAN-01).
    [Setup]    Start Node And Connect
    [Teardown]    Stop Node
    ${r}=    Run On Target Test    can_selftest    timeout=20    expect=${EMPTY}
    Log    can_selftest reply ${r}
    ${frames_ok}=    Evaluate    int('${r}'[0:2], 16)
    Should Be True    ${frames_ok} >= 2    frames matched ${frames_ok}
    ${s}=    Get Stats
    Should Be Equal As Integers    ${s}[${6}][11]    0    error state active

RN-CAN-03 RX Hook Runs After Frames Reach The Ring
    [Documentation]    BM-CAN-08 (repo 3 RX hook): the test agent registers a counting hook before
    ...                bm_can_init. The silent loopback self-test receives its frames through the
    ...                CAN1 RX interrupts, so the hook runs at least once per received frame batch,
    ...                in interrupt context, with a pending count that never exceeds the 64-frame
    ...                ring. Hook order, the drop path and the NULL hook are host tests (UT-CAN-06).
    [Setup]    Start Node And Connect
    [Teardown]    Stop Node
    ${before}=    Run On Target Test    can_rx_hook
    ${calls0}=    Evaluate    int.from_bytes(bytes.fromhex('${before}')[0:4], 'little')
    ${r}=    Run On Target Test    can_selftest    timeout=20    expect=${EMPTY}
    ${frames_ok}=    Evaluate    int('${r}'[0:2], 16)
    ${after}=    Run On Target Test    can_rx_hook
    ${calls}=    Evaluate    int.from_bytes(bytes.fromhex('${after}')[0:4], 'little')
    ${maxp}=    Evaluate    int.from_bytes(bytes.fromhex('${after}')[8:12], 'little')
    Should Be True    ${calls} > ${calls0}    hook calls ${calls0} then ${calls}
    Should Be True    ${calls} - ${calls0} >= 1 and ${frames_ok} >= 2    frames ${frames_ok}
    Should Be True    1 <= ${maxp} <= 64    largest pending ${maxp}

RN-CAN-02 Two Machines Exchange 1000 Frames Each Way In Order
    [Documentation]    BM-CAN-07, BM-CAN-08, ADR-008: frames sent through the 32-frame queue and
    ...                three mailboxes (TXFP = 1) arrive at the other node complete and in order.
    ...                Frames are sent 300 us apart, about one frame time at 500 kbit/s: Renode's
    ...                hub delivers a burst at once, and without the gap the receiver's 3-frame
    ...                hardware FIFO overflowed (RFLM = 1 keeps the oldest three).
    [Teardown]    Reset Emulation
    Two Nodes On A CAN Hub
    ${a}=    Evaluate    __import__('BmProto').BmProto()    modules=sys
    ${b}=    Evaluate    __import__('BmProto').BmProto()    modules=sys
    Call Method    ${a}    connect_proto    ${UART_PORT}
    Call Method    ${b}    connect_proto    ${PORT_B}
    Call Method    ${a}    wait_for_console_text    test_agent ready    120
    Call Method    ${b}    wait_for_console_text    test_agent ready    120
    ${n}=    Call Method    ${a}    can_exchange    ${b}    1000    0x181
    Should Be Equal As Integers    ${n}    1000
    ${n}=    Call Method    ${b}    can_exchange    ${a}    1000    0x182
    Should Be Equal As Integers    ${n}    1000
    Call Method    ${a}    disconnect_proto
    Call Method    ${b}    disconnect_proto
