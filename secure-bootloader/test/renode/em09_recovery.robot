*** Settings ***
Documentation     Recovery and the golden image.
...               EM-09 application-to-bootloader handoff through RTC_BKP0R = "PROG" (SB-BOOT-08).
...               EM-10 both slots corrupt: golden boots in GOLDEN mode; golden corrupt too:
...                     recovery mode with its banner (SB-BOOT-07, SB-REC-01, SB-REC-03, SB-REC-05, SB-REC-06).
...               The banner is a COBS frame on USART2 with no newline, so it is matched as a prompt.
Resource          common.resource
Test Teardown     Reset Emulation

*** Keywords ***
Wait For Banner
    [Arguments]    ${text}    ${timeout}=20
    Wait For Prompt On Uart    ${text}    timeout=${timeout}

*** Test Cases ***
EM-09 PROG Magic Enters Recovery
    Create Node
    Load Image    app_prog_A.tsn    ${SLOT_A}
    Start Emulation
    Wait For App    TESTAPP A v1.0.0\\+1 mode=01 slot=00
    Wait For App    PROG
    # The image wrote "PROG" to RTC_BKP0R and reset: the bootloader serves
    # UDS instead of booting it (reason 2 = PROG magic), and consumes the magic.
    Wait For Banner    TSNBL 0.2.4 UID=303132333435363738393A3B MODE=1 REASON=2
    ${bkp0}=    Read Word    0x40002850
    Should Be Equal As Integers    ${bkp0}    0

EM-10 Both Slots Corrupt Golden Boots Then Recovery
    Create Node
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Load Image    app_v1_B.tsn    ${SLOT_B}
    Load Image    golden.tsn    ${GOLDEN}
    Start Emulation
    Wait For App    TESTAPP A .* mode=01 slot=00
    Wait For App    RUNNING
    Execute Command    pause
    # Bit rot in both slots (FI-06 style, written through the bus).
    Corrupt Byte    0x08020600
    Corrupt Byte    0x08080600
    Reset Node
    Start Emulation
    Wait For App    TESTAPP G v1.0.0\\+1 mode=04 slot=02 share=ok
    Wait For App    STATE active=02 trial=ff A=00 B=00 G=a5
    Execute Command    pause
    # Golden corrupt too: recovery, reason 5 (no image).
    Corrupt Byte    0x080E0600
    Reset Node
    Start Emulation
    Wait For Prompt On Uart    MODE.1 REASON.5    treatAsRegex=true    timeout=20
