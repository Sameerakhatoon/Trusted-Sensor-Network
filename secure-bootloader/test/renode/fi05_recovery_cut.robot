*** Settings ***
Documentation     FI-05: power cut during a download in recovery mode (spec M8, SB-REC-05, SB-META-07).
...               The node is in recovery by request (app_prog_A wrote the PROG magic), tsn-tester
...               runs the full update of slot B over the UART link, and the FI-02 hook resets the
...               machine at a chosen flash operation of that update: during the erase of slot B,
...               while TransferData blocks are being programmed, or at the check routine's PENDING
...               record. After the cut the node must come back by itself (application A, which asks
...               for recovery again), slot B must not be PENDING unless the cut came after the
...               PENDING record was complete, and a second full update must succeed and boot B as
...               a trial.
Library           TsnTester.py
Library           OperatingSystem
Resource          common.resource
Test Teardown     Run Keywords    Disconnect    AND    Reset Emulation

*** Variables ***
${PTY}            /tmp/tsn-fi05-uart
${COUNT}          ${ROOT}/build/renode/fi05.count
${ARM}            ${ROOT}/build/renode/fi05.target

*** Keywords ***
Node In Recovery With Hook
    [Arguments]    ${run}
    Remove File    ${ARM}
    Remove File    ${COUNT}.cut
    Create Node    tester=False
    Execute Command    emulation CreateUartPtyTerminal "uds" "${PTY}" true
    Execute Command    connector Connect sysbus.usart2 uds
    Load Image    app_prog_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    ${imp}=    Set Variable    import sys; sys.path.insert(0, '${TSN_RENODE}'); import fi02_hook
    ${args}=    Set Variable    machine, offset, value, ${run}, 'file:${ARM}', 'before', '${COUNT}'
    Execute Command    sysbus SetHookBeforePeripheralWrite sysbus.flash_controller "${imp}; value = fi02_hook.before(${args})"
    Connect Uart    ${PTY}
    Start Emulation
    ${b}=    Wait For Banner    30
    Should Contain    ${b}    REASON=2

Cut Update At
    [Arguments]    ${run}    ${k}    ${kind}    ${expect}=recovery
    [Documentation]    Arm the cut k flash operations after the boot's own, run the update, check
    ...    the cut hit the kind of operation the test names ("erase" or "program", from the FLASH_CR
    ...    value the hook logged), and check what the node does next: "recovery" (slot B not
    ...    PENDING, application A asks for recovery again), or "either" that or a trial of B.
    Node In Recovery With Hook    ${run}
    ${c0}=    Get File    ${COUNT}
    ${target}=    Evaluate    str(int(${c0}) + ${k})
    Create File    ${ARM}    ${target}
    ${ok}=    Run Keyword And Return Status    Update Slot    B    ${FW}/app_v2_B.tsn
    File Should Exist    ${COUNT}.cut    the cut at operation ${target} did not happen
    ${cut}=    Get File    ${COUNT}.cut
    ${cut}=    Evaluate    $cut.strip()
    Log    cut: ${cut} (update completed before the reset: ${ok})    console=True
    ${is_erase}=    Evaluate    (int($cut.split("cr=")[1], 16) >> 16) & 1 == 1
    IF    "${kind}" == "erase"
        Should Be True    ${is_erase}    expected an erase, cut ${cut}
    ELSE
        Should Not Be True    ${is_erase}    expected a program call, cut ${cut}
    END
    # "either": a cut at the PENDING record may land before or after the CRC
    # word (Renode's reset is requested, not immediate); both are whole states.
    ${banner}=    Run Keyword And Return Status    Wait For Banner    60
    IF    not ${banner}
        Should Be Equal    ${expect}    either    no recovery banner after a cut at op ${k}
        Wait For App Text    TESTAPP B v1.1.0\\+2 mode=02 slot=01    60
        Log    the PENDING record was complete: B boots as a trial
        RETURN
    END
    # The node came back on its own: A ran and asked for recovery again.
    ${s}=    Boot State Field    state
    Should Not Contain    ${s}    'PENDING'    slot B PENDING after a cut before its record was complete
    # A second update succeeds and boots B as a trial. One retry: the emulated
    # UART drops a frame under load now and then (docs/emulator-vs-hardware.md).
    ${reason}=    Wait Until Keyword Succeeds    2x    1s    Update Slot    B    ${FW}/app_v2_B.tsn
    Should Be Equal As Integers    ${reason}    0
    Ecu Reset
    Wait For App Text    TESTAPP B v1.1.0\\+2 mode=02 slot=01    60

*** Test Cases ***
# The update's flash operations, from a trace of an uncut run (phase "trace" of
# the hook): the erase routine's EMPTY record, body (0) and CRC word (1); the
# three 128 KB erases of slot B (2 to 4); one program call per 256-byte
# TransferData block (5 to 62 for the 14.6 KB image); the check routine's
# PENDING record, body (63) and CRC word (64).
FI-05 Cut At The EMPTY Record Before The Erase
    Cut Update At    1    0    program

FI-05 Cut During The First Sector Erase Of Slot B
    Cut Update At    2    2    erase

FI-05 Cut During The Third Sector Erase Of Slot B
    Cut Update At    3    4    erase

FI-05 Cut While Programming TransferData Blocks
    Cut Update At    4    12    program

FI-05 Cut At The PENDING Record Body
    Cut Update At    5    63    program    either

FI-05 Cut At The PENDING Record's CRC Word
    Cut Update At    6    64    program    either
