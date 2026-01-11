*** Settings ***
Documentation     EM-15 cross-repo system check (M11): the real application image of repo 3
...               (rtos-internals, build/stm32f407/app/node_slotA.tsn, signed with the shared dev
...               keys) is installed through this bootloader's UDS server over CAN from tsn-tester,
...               verified at install and at boot, and started. The node starts with no application
...               at all, so it is in recovery with reason 5 (no image) until the download.
...               Skipped when repo 3's image has not been built or ${CANIF} is not up.
Library           TsnTester.py
Library           OperatingSystem
Library           Process
Resource          common.resource
Test Setup        Require Inputs
Test Teardown     Run Keywords    Disconnect    AND    Reset Emulation

*** Variables ***
${CANIF}          vcan1
${REPO3_IMAGE}    %{HOME}/embedded/rtos-internals/build/stm32f407/app/node_slotA.tsn
${SNAPSHOT}       ${ROOT}/build/renode/repo3_node_slotA.tsn

*** Keywords ***
Require Inputs
    ${ok}=    Run Keyword And Return Status    Directory Should Exist    /sys/class/net/${CANIF}
    Skip If    not ${ok}    pending vcan: ${CANIF} is not up on this host
    ${img}=    Run Keyword And Return Status    File Should Exist    ${REPO3_IMAGE}
    Skip If    not ${img}    repo 3's node_slotA.tsn is not built
    # Repo 3 rebuilds its image while it works: take a snapshot, and check the
    # snapshot with this repo's own verifier at install strictness first.
    Copy File    ${REPO3_IMAGE}    ${SNAPSHOT}
    ${r}=    Run Process    ${ROOT}/.venv/bin/python    -m    tsnsign    verify    --roots
    ...    ${ROOT}/keys/dev/roots.json    --in    ${SNAPSHOT}    --slot    A
    ...    env:PYTHONPATH=${ROOT}/tools/tsnsign
    Log    tsnsign verify: ${r.stdout}    console=True
    Should Start With    ${r.stdout}    OK 0x00

Boot Share Mode Is Set
    ${w}=    Read Word    0x2001F80C
    ${mode}=    Evaluate    ${w} & 0xFF
    Should Be True    ${mode} != 0    boot share mode not written yet

*** Test Cases ***
EM-15 Repo 3 Application Installed Over CAN And Booted
    Create Node    tester=False
    Create Terminal Tester    sysbus.usart2    timeout=30
    Execute Command    emulation CreateCANHub "canHub"
    Execute Command    connector Connect sysbus.can1 canHub
    Execute Command    machine CreateSocketCANBridge "canBridge" "${CANIF}"
    Execute Command    connector Connect sysbus.canBridge canHub
    Connect Can    ${CANIF}    0
    Start Emulation
    Wait For Prompt On Uart    TSNBL 0.2.3 UID=303132333435363738393A3B MODE=1 REASON=5    timeout=30
    ${r}=    Request    1002
    Should Be Equal    ${r}    5002003201F4
    # Repo 3's image (about 65 KB) is the first to cross into the upper half of
    # sector 5, which is how this suite found Renode's sector-size bug
    # (tools/renode/flash_erase_fix.py): before the fix, install verification
    # answered 0x13 (TAIL) because the unerased half read 0x00.
    ${reason}=    Update Slot    A    ${SNAPSHOT}    1024
    Should Be Equal As Integers    ${reason}    0    install verification of repo 3's image
    Ecu Reset
    # The bootloader verifies the image again and jumps. The boot share it left
    # (boot/boot_share.h) says: trial (mode 2) of slot A (0), counter 1.
    # Wait for the boot share's mode byte rather than a fixed wall-clock time:
    # the magic is written early in the boot and the mode only at the jump, and
    # on a loaded machine Renode can take longer than 10 s of wall time to verify
    # a 72 KB image (the v0.2.3 release check read magic present, mode 0).
    Wait Until Keyword Succeeds    120s    2s    Boot Share Mode Is Set
    Execute Command    pause
    ${magic}=    Read Word    0x2001F800
    Should Be Equal As Integers    ${magic}    0x52485342    boot share magic "BSHR"
    ${w}=    Read Word    0x2001F80C
    ${mode}=    Evaluate    ${w} & 0xFF
    ${slot}=    Evaluate    (${w} >> 8) & 0xFF
    Should Be Equal As Integers    ${mode}    2    boot mode (2 = trial)
    Should Be Equal As Integers    ${slot}    0    boot slot (0 = A)
    ${ctr}=    Read Word    0x2001F818
    Should Be Equal As Integers    ${ctr}    1    security counter of repo 3's image
