*** Settings ***
Documentation     EM-05 boot state compaction on the real firmware, with the 4-record test
...               build (fw-em05, TSN_BS_RECORDS_PER_SECTOR=4) across more than 50 transitions
...               (SB-META-05). The CYCLE test application confirms each trial and then
...               re-installs the other slot from inside the application (EMPTY, then PENDING
...               with the image digest), so every boot writes records: five per slot switch,
...               and a sector of four records fills on almost every boot. The node must keep
...               switching, the newest record must always be found, and both sectors must have
...               been erased many times.
Library           String
Resource          common.resource
Test Teardown     Reset Emulation

*** Variables ***
${FW}             ${ROOT}/build/fw-em05/firmware
${BOOTLOADER}     ${ROOT}/build/fw-em05/firmware/bootloader.elf
${SWITCHES}       12

*** Keywords ***
Sector Erase Count
    [Arguments]    ${base}
    ${magic}=    Read Word    ${base}
    Should Be Equal As Integers    ${magic}    0x43455342    sector header magic "BSEC"
    ${n}=    Read Word    ${base + 4}
    RETURN    ${n}

*** Test Cases ***
EM-05 Compaction Across Fifty Transitions
    Create Node
    Load Image    app_cyc_A.tsn    ${SLOT_A}
    Load Image    app_cyc_B.tsn    ${SLOT_B}
    Start Emulation
    FOR    ${i}    IN RANGE    ${SWITCHES}
        Wait For App    CYCLE other=0[01] empty=00 pending=00    timeout=60
        Wait For App    TESTAPP [AB] v1.0.0\\+1 mode=02    timeout=60
        Wait For App    CONFIRM rc=00    timeout=30
    END
    ${line}=    Wait For App    TESTAPP [AB] v1.0.0\\+1 mode=01 .* seq=[0-9a-f]{8}    timeout=60
    ${seq}=    Get Regexp Matches    ${line}    seq=([0-9a-f]{8})    1
    ${seq}=    Convert To Integer    ${seq}[0]    16
    Should Be True    ${seq} >= 50    newest record seq ${seq} after ${SWITCHES} switches
    Execute Command    pause
    ${a}=    Sector Erase Count    ${0x08008000}
    ${b}=    Sector Erase Count    ${0x0800C000}
    ${total}=    Evaluate    ${a} + ${b}
    Log    S2 erased ${a} times, S3 ${b} times, newest seq ${seq}
    # 4 records per sector and five records per switch: at least one
    # compaction per switch.
    Should Be True    ${total} >= ${SWITCHES}    only ${total} erases in ${SWITCHES} switches
    Should Be True    abs(${a} - ${b}) <= 1    the two sectors alternate
