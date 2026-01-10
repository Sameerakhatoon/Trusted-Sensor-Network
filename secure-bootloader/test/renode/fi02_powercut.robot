*** Settings ***
Documentation     FI-02: the Renode power-cut campaign (spec s6.19.2 level 2, SB-FI-03). The real
...               bootloader binary and the CYCLE test application (both linking lib/bootstate)
...               run slot switch after slot switch on the 4-record build, so the window covers
...               provisioning of a blank store, record writes by the bootloader and by the
...               application through two different flash drivers, and compaction. A hook on
...               FLASH_CR (tools/renode/fi02_hook.py) counts flash operations and resets the
...               machine at operation N, before or after it starts, for every N of the window.
...               After each cut the node must keep switching slots: two more complete
...               re-installs with no error code. A run whose cut never lands fails (until
...               v0.2.1 such runs passed, so operations past the second switch went uncut). Renode's flash writes are atomic, so torn words
...               are FI-01's job; RCC_CSR reset flags are not modelled.
...               Results: build/renode/fi02.csv, one row per cut.
Library           OperatingSystem
Resource          common.resource
Test Teardown     Reset Emulation

*** Variables ***
${FW}             ${ROOT}/build/fw-em05/firmware
${BOOTLOADER}     ${ROOT}/build/fw-em05/firmware/bootloader.elf
${COUNT}          ${ROOT}/build/renode/fi02.count
${CSV}            ${ROOT}/build/renode/fi02.csv
# Slot switches in the counting run; the window is every operation up to
# the third re-install.
${WINDOW}         3
# A cut run switches at most this often while waiting for its cut to land.
${MAX_SWITCHES}   4

*** Keywords ***
Node With Hook
    [Arguments]    ${run}    ${target}    ${phase}
    Create Node
    Load Image    app_cyc_A.tsn    ${SLOT_A}
    Load Image    app_cyc_B.tsn    ${SLOT_B}
    Remove File    ${COUNT}.cut
    ${args}=    Set Variable    machine, offset, value, ${run}, ${target}, '${phase}', '${COUNT}'
    ${imp}=    Set Variable    import sys; sys.path.insert(0, '${TSN_RENODE}'); import fi02_hook
    Execute Command    sysbus SetHookBeforePeripheralWrite sysbus.flash_controller "${imp}; value = fi02_hook.before(${args})"
    Start Emulation

Keeps Switching
    [Arguments]    ${times}
    FOR    ${i}    IN RANGE    ${times}
        Wait For App    CYCLE other=0[01] empty=00 pending=00    timeout=90
    END

Cut Lands Then Keeps Switching
    # The window was counted over ${WINDOW} switches, so a cut can land as late as the
    # last of them: switch until the hook reports the cut, then demand two more.
    FOR    ${i}    IN RANGE    ${MAX_SWITCHES}
        ${cut}=    Run Keyword And Return Status    File Should Exist    ${COUNT}.cut
        IF    ${cut}    BREAK
        Wait For App    CYCLE other=0[01] empty=00 pending=00    timeout=90
    END
    File Should Exist    ${COUNT}.cut    the cut never landed
    Keeps Switching    2

*** Test Cases ***
FI-02 Count The Window
    Node With Hook    0    -1    none
    Keeps Switching    ${WINDOW}
    ${n}=    Get File    ${COUNT}
    ${n}=    Convert To Integer    ${n}
    Should Be True    ${n} > 10    only ${n} flash operations in ${WINDOW} switches
    Set Suite Variable    ${OPS}    ${n}
    Create File    ${CSV}    run,op,phase,cut,result\n
    Log    window: ${n} flash operations

FI-02 Cut At Every Operation
    Variable Should Exist    ${OPS}
    ${fails}=    Create List
    ${run}=    Set Variable    ${1}
    FOR    ${op}    IN RANGE    ${OPS}
        FOR    ${phase}    IN    before    after
            Node With Hook    ${run}    ${op}    ${phase}
            ${ok}=    Run Keyword And Return Status    Cut Lands Then Keeps Switching
            ${cut}=    Run Keyword And Return Status    File Should Exist    ${COUNT}.cut
            ${what}=    Run Keyword If    ${cut}    Get File    ${COUNT}.cut    ELSE    Set Variable    no cut
            ${what}=    Evaluate    """${what}""".strip()
            ${res}=    Set Variable If    ${ok}    PASS    FAIL
            Append To File    ${CSV}    ${run},${op},${phase},${what},${res}\n
            IF    not ${ok}    Append To List    ${fails}    ${op} ${phase}
            Reset Emulation
            ${run}=    Evaluate    ${run} + 1
        END
    END
    ${total}=    Evaluate    2 * ${OPS}
    Log    FI-02: ${total} cuts, failures: ${fails}
    Should Be Empty    ${fails}
