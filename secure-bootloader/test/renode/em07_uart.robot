*** Settings ***
Documentation     UDS over the COBS UART link, driven by tsn-tester through a Renode server
...               pty terminal on USART2.
...               EM-07 full update over UART: recovery entered by request, erase, download,
...                     exit CRC, check routine, reset, trial, confirm, commit (SB-UART-05, SB-REC-05).
...               EM-11 every DID of s6.13.4 read and parsed (SB-PROT-05, SB-META-09).
Library           TsnTester.py
Resource          common.resource
Test Teardown     Run Keywords    Disconnect    AND    Reset Emulation

*** Variables ***
${PTY}            /tmp/tsn-em07-uart

*** Keywords ***
Node In Recovery With A
    Create Node    tester=False
    Execute Command    emulation CreateUartPtyTerminal "uds" "${PTY}" true
    Execute Command    connector Connect sysbus.usart2 uds
    Load Image    app_prog_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    # Connect before starting, or the banner is sent before anyone listens.
    Connect Uart    ${PTY}
    Start Emulation
    ${b}=    Wait For Banner    30
    Should Contain    ${b}    REASON=2

*** Test Cases ***
EM-07 Full Update Over UART
    Node In Recovery With A
    ${r}=    Request    1002
    Should Be Equal    ${r}    5002003201F4
    ${reason}=    Update Slot    B    ${FW}/app_v2_B.tsn
    Should Be Equal As Integers    ${reason}    0
    ${p}=    Pending Responses Seen
    Should Be True    ${p} >= 4    0x78 before each of three erases and the check
    ${s}=    Boot State Field    state
    Should Contain    ${s}    'PENDING'
    Ecu Reset
    # The node resets into the trial of B; the image confirms; next boot commits.
    Wait For App Text    TESTAPP B v1.1.0\\+2 mode=02 slot=01    30
    Wait For App Text    CONFIRM rc=00    30
    Reset Node
    Wait For App Text    TESTAPP B v1.1.0\\+2 mode=01 slot=01    30
    Wait For App Text    floor=00000006    30

EM-11 Every DID Read And Parsed
    Node In Recovery With A
    ${v}=    Read Did    F180
    Should Start With    ${v}    54534E424C20302E322E34
    ${v}=    Read Did    F181
    Should Be Equal    ${v}    01000000
    ${v}=    Read Did    F186
    Should Be Equal    ${v}    01
    ${v}=    Read Did    F18C
    Should Be Equal    ${v}    333033313332333333343335333633373338333933413342
    ${v}=    Read Did    F191
    Should Be Equal    ${v}    4071000104000413
    ${v}=    Read Did    FD10
    Should Be Equal    ${v}    01
    ${mode}=    Boot State Field    mode
    Should Be Equal    ${mode}    1
    ${flags}=    Boot State Field    flags
    Should Be Equal    ${flags}    0
    ${v}=    Read Did    FD02
    Should Match Regexp    ${v}    ^[0-9A-F]{64}$
    ${v}=    Read Did    FD01
    Should Start With    ${v}    42534852
    ${r}=    Request    22FD99
    Should Be Equal    ${r}    7F2231
