*** Settings ***
Documentation     A/B, trial and rollback on the real bootloader binary in Renode.
...               EM-03 PENDING image in B: trial, confirm request from the image, commit on the
...                     next boot (SB-BOOT-03, SB-BOOT-10, SB-META-04, SB-CTR-04).
...               EM-04 image linked for A written to B: refused with SLOT_MISMATCH (SB-IMG-07).
...               EM-06 rollback refusal: counter below the floor (SB-CTR-02).
...               EM-13 trial image that never confirms: three IWDG resets, then rollback
...                     (SB-BOOT-04, SB-BOOT-05, SB-HO-06).
...               The PENDING record is written into emulated flash the way the
...               application's update agent leaves it (TsnMeta.py builds it).
Library           TsnMeta.py
Resource          common.resource
Test Teardown     Reset Emulation

*** Keywords ***
Provisioned Node With A
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Start Emulation
    Wait For App    TESTAPP A .* seq=00000001
    Wait For App    RUNNING
    Execute Command    pause

Stage Pending B
    [Arguments]    ${file}
    Load Image    ${file}    ${SLOT_B}
    @{w}=    State Record Words    2    A    CONFIRMED    PENDING    CONFIRMED
    ...    digest_a_file=${FW}/app_v1_A.tsn    digest_b_file=${FW}/${file}    floor=5    golden_floor=1
    ...    event=1
    FOR    ${i}    IN RANGE    16
        ${addr}=    Evaluate    0x08008080 + 4 * ${i}
        Execute Command    sysbus WriteDoubleWord ${addr} ${w}[${i}]
    END
    Reset Node
    Start Emulation

*** Test Cases ***
EM-03 Trial Then Confirm Then Commit
    Provisioned Node With A
    Stage Pending B    app_v2_B.tsn
    # Boot 1: B verified and started in TRIAL; the image confirms.
    Wait For App    TESTAPP B v1.1.0\\+2 mode=02 slot=01 share=ok .* ctr=00000006 floor=00000005
    Wait For App    STATE active=00 trial=01 A=a5 B=3c G=a5 floor=00000005
    Wait For App    CONFIRM rc=00
    # Boot 2: re-verified and committed: B active, the floor raised only now.
    Reset Node
    Wait For App    TESTAPP B v1.1.0\\+2 mode=01 slot=01 share=ok .* floor=00000006
    Wait For App    STATE active=01 trial=ff A=a5 B=a5 G=a5 floor=00000006
    # Boot 3: a normal boot of B; A (counter 5) is now below the floor.
    Reset Node
    Wait For App    TESTAPP B v1.1.0\\+2 mode=01 slot=01

EM-04 Image Linked For A In Slot B Is Refused
    Provisioned Node With A
    Stage Pending B    app_v1_A.tsn
    # SLOT_MISMATCH: B marked BAD, A keeps running.
    Wait For App    TESTAPP A v1.0.0\\+1 mode=01 slot=00
    Wait For App    STATE active=00 trial=ff A=a5 B=00

EM-06 Counter Below Floor Is Refused
    Provisioned Node With A
    Stage Pending B    app_old_B.tsn
    # Counter 4 < floor 5: COUNTER_LOW, never trialled.
    Wait For App    TESTAPP A v1.0.0\\+1 mode=01 slot=00
    Wait For App    STATE active=00 trial=ff A=a5 B=00

EM-13 Hanging Trial Rolls Back After Three IWDG Resets
    Provisioned Node With A
    Stage Pending B    app_hang_B.tsn
    # Three trial boots, each ended by the watchdog (about 4 s of emulated time).
    Wait For App    TESTAPP B v1.2.0\\+3 mode=02 slot=01    timeout=30
    Wait For App    HANG
    Wait For App    TESTAPP B v1.2.0\\+3 mode=02 slot=01    timeout=30
    Wait For App    TESTAPP B v1.2.0\\+3 mode=02 slot=01    timeout=30
    # Fourth boot: attempts exhausted, B marked BAD, rollback to A.
    Wait For App    TESTAPP A v1.0.0\\+1 mode=03 slot=00 .* rbreason=14    timeout=30
    Wait For App    STATE active=00 trial=ff A=a5 B=00
