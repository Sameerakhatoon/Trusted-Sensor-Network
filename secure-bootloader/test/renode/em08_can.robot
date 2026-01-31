*** Settings ***
Documentation     UDS over ISO-TP on CAN, driven by tsn-tester on the host through Renode's
...               SocketCAN bridge: host can-isotp socket on ${CANIF} <-> bridge <-> CAN hub
...               <-> the node's bxCAN1 (emulator-first plan, M6).
...               EM-08 full update over CAN with 1,024-byte TransferData blocks: session,
...                     erase with response pending, download, exit, check routine marks the
...                     slot PENDING, ECUReset answered before the reset, trial, confirm, commit
...                     (SB-ISO-02, SB-UDS-08, SB-UDS-11, SB-UDS-13).
...               One test per suite run: a second SocketCAN bridge created after Reset
...               Emulation took Renode down (docs/emulator-vs-hardware.md).
...               The spec's variant with a second Renode machine running a tester firmware is
...               not used: the host stack is the one HIL-07 drives on the board.
...               ${CANIF} is a vcan interface that must already be up (ip link add vcan1 type
...               vcan); the suite is skipped when it is missing.
Library           TsnTester.py
Library           OperatingSystem
Resource          common.resource
Test Setup        Require Vcan
Test Teardown     Run Keywords    Disconnect    AND    Reset Emulation

*** Variables ***
${CANIF}          vcan1

*** Keywords ***
Require Vcan
    ${ok}=    Run Keyword And Return Status    Directory Should Exist    /sys/class/net/${CANIF}
    Skip If    not ${ok}    pending vcan: ${CANIF} is not up on this host

Node On The Bus In Recovery With A
    Create Node    tester=False
    # No pause on match: the host keeps talking to the node between waits.
    Create Terminal Tester    sysbus.usart2    timeout=30
    Execute Command    emulation CreateCANHub "canHub"
    Execute Command    connector Connect sysbus.can1 canHub
    Execute Command    machine CreateSocketCANBridge "canBridge" "${CANIF}"
    Execute Command    connector Connect sysbus.canBridge canHub
    Load Image    app_prog_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Connect Can    ${CANIF}    0
    Start Emulation
    # The banner is a COBS frame with no newline, so it is matched as a prompt.
    # Renode's keyword server reads "NAME=value" as a named argument, so the
    # pattern starts with text that has a space before the first "=".
    Wait For Prompt On Uart    TSNBL 0.2.4 UID=303132333435363738393A3B MODE=1 REASON=2    timeout=30

*** Test Cases ***
EM-08 Full Update Over CAN
    Node On The Bus In Recovery With A
    ${r}=    Request    3E00
    Should Be Equal    ${r}    7E00
    # Functional 3E 80 (suppressPosRsp) is acted on silently, and a
    # physical request to node index 1 reaches nobody (SB-ISO-02).
    ${r}=    Functional Request Silent    3E80
    Should Be True    ${r}
    ${r}=    Request To Node Expect Silence    1    3E00
    Should Be True    ${r}
    ${r}=    Request    1002
    Should Be Equal    ${r}    5002003201F4
    ${r}=    Request    22F186
    Should Be Equal    ${r}    62F18602
    ${reason}=    Update Slot    B    ${FW}/app_v2_B.tsn    1024
    Should Be Equal As Integers    ${reason}    0
    ${p}=    Pending Responses Seen
    Should Be True    ${p} >= 4    0x78 before each of three erases and the check
    ${s}=    Boot State Field    state
    Should Contain    ${s}    'PENDING'
    Ecu Reset
    Wait For App    TESTAPP B v1.1.0\\+2 mode=02 slot=01    timeout=30
    Wait For App    CONFIRM rc=00
    Reset Node
    Wait For App    TESTAPP B v1.1.0\\+2 mode=01 slot=01 .* floor=00000006    timeout=30
