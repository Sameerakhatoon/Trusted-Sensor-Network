*** Settings ***
Documentation     EM-01 normal boot of a valid image in slot A, provisioning, jump (SB-BOOT-01, SB-CRY-01, SB-BOOT-11).
...               EM-02 handoff state seen by the image: VTOR, initial MSP, NVIC clear, CONTROL (SB-HO-01..05).
...               EM-12 boot share and measured-boot event log checked by the image (SB-MEAS-01, SB-MEAS-03).
...               The store image of docs/renode-bringup.md option B is accepted as a provisioned node.
Library           Process
Resource          common.resource
Test Teardown     Reset Emulation

*** Test Cases ***
EM-01 Valid Image In A Boots After Provisioning
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Start Emulation
    ${l}=    Wait For App    TESTAPP A v1.0.0\\+1 mode=01 slot=00 share=ok
    Wait For App    STATE active=00 trial=ff A=a5 B=ff G=a5 floor=00000005
    Wait For App    RUNNING
    # A second boot writes nothing (SB-BOOT-11): the metadata sequence stays.
    Reset Node
    ${l2}=    Wait For App    TESTAPP A .* seq=00000001

EM-02 Handoff State
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Start Emulation
    # VTOR at slot base + 0x200, MSP from the image, no NVIC line enabled,
    # CONTROL = 0 (privileged, MSP, no FPU context).
    Wait For App    TESTAPP A .* vtor=08020200 msp=10010000 nvic=00000000 control=00

EM-12 Boot Share And Event Log
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Start Emulation
    Wait For App    TESTAPP A .* share=ok .* events=05 .* ctr=00000005 floor=00000005

EM-01 Tampered Image Is Refused
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Corrupt Byte    0x08020400
    Start Emulation
    # Slot A fails verification at provisioning: the golden image runs.
    Wait For App    TESTAPP G v1.0.0\\+1 mode=04 slot=02 share=ok

EM-01 Store Image From make_store Is Accepted
    # docs/renode-bringup.md option B, checked by the real bootloader: the
    # record is taken as is (no PROVISION write, seq stays 1) and the CONFIG
    # record's node number 3 gives node index 2.
    ${store}=    Set Variable    ${ROOT}/build/renode/store-em01.bin
    ${r}=    Run Process    python3    ${ROOT}/tools/renode/make_store.py    --slot-a    ${FW}/app_v1_A.tsn
    ...    --golden    --node    3    --floor    5    --out    ${store}
    Should Be Equal As Integers    ${r.rc}    0    ${r.stderr}
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Execute Command    sysbus LoadBinary @${store} 0x08008000
    Start Emulation
    Wait For App    TESTAPP A v1.0.0\\+1 mode=01 slot=00 share=ok .* seq=00000001
    Wait For App    STATE active=00 trial=ff A=a5 B=ff G=a5 floor=00000005 node=02
