*** Settings ***
Documentation     EM-14 protection against this repo's option-byte model (tools/renode/optbytes.py, M9):
...               the factory option bytes decode as an open development part (DID 0xFD00 flags 0x00);
...               provisioned production values (RDP 1, WRP on S0, S1, S11, BOR 3, hardware IWDG) are
...               reported as a mismatch on a development bootloader (flags 0x1C: RDP 1, WRP as
...               expected, mismatch), SB-PROT-05; after the jump FLASH_OPTCR is locked until reset
...               and the correct key sequence no longer unlocks it, SB-PROT-04; and an erase of a
...               write-protected slot sector fails in the flash controller with NRC 0x72, SB-PROT-02
...               (the golden slot never gets that far without SecurityAccess: NRC 0x33, SB-UDS-12).
Library           TsnTester.py
Resource          common.resource
Test Teardown     Run Keywords    Disconnect    AND    Reset Emulation

*** Variables ***
${PTY}            /tmp/tsn-em14-uart
${FACTORY}        0x0FFFAAED
${PROVISIONED}    0x07FC55C0
${PROVISIONED_S8}    0x06FC55C0

*** Keywords ***
Option Byte Model
    [Arguments]    ${init}
    ${imp}=    Set Variable    import sys; sys.path.insert(0, '${TSN_RENODE}'); import optbytes
    # A new machine is a power-on: end any lock-until-reset left by the previous test.
    Execute Command    python "import sys; sys.tsn_resets = getattr(sys, 'tsn_resets', 0) + 1"
    Execute Command    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x08 "${imp}; value = optbytes.keyr(value, ${init})"
    Execute Command    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x14 "${imp}; value = optbytes.optcr_write(value, ${init})"
    Execute Command    sysbus.flash_controller AddAfterReadDoubleWordHook 0x14 "${imp}; value = optbytes.optcr_read(value, ${init})"
    # One hook per register: replace the common erase-size fix with one that
    # applies both it and the WRP check.
    Execute Command    sysbus.flash_controller RemoveBeforeWriteDoubleWordHook 0x10
    Execute Command    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x10 "${imp}; import flash_erase_fix; value = optbytes.cr_write(flash_erase_fix.cr_write(value), ${init})"
    Execute Command    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x0C "${imp}; value = optbytes.sr_write(value, ${init})"
    Execute Command    sysbus.flash_controller AddAfterReadDoubleWordHook 0x0C "${imp}; value = optbytes.sr_read(value, ${init})"

Node In Recovery With Option Bytes
    [Arguments]    ${init}
    Create Node    tester=False
    Option Byte Model    ${init}
    Execute Command    emulation CreateUartPtyTerminal "uds" "${PTY}" true
    Execute Command    connector Connect sysbus.usart2 uds
    Load Image    app_prog_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Connect Uart    ${PTY}
    Start Emulation
    ${b}=    Wait For Banner    30
    Should Contain    ${b}    REASON=2

FD00 Flags Should Be
    [Arguments]    ${hex}
    ${v}=    Read Did    FD00
    ${flags}=    Evaluate    "${v}"[54:56]
    Should Be Equal    ${flags}    ${hex}    DID 0xFD00 byte 27 (flags)

*** Test Cases ***
EM-14 Factory Option Bytes Are An Open Development Part
    Node In Recovery With Option Bytes    ${FACTORY}
    FD00 Flags Should Be    00

EM-14 Provisioned Production Option Bytes Are A Mismatch On Dev
    Node In Recovery With Option Bytes    ${PROVISIONED}
    FD00 Flags Should Be    1C

EM-14 Option Bytes Locked Until Reset After The Jump
    Create Node
    Option Byte Model    ${FACTORY}
    Load Image    app_v1_A.tsn    ${SLOT_A}
    Load Image    golden.tsn    ${GOLDEN}
    Start Emulation
    Wait For App    RUNNING
    Execute Command    pause
    # The application's view: OPTLOCK set, and the correct keys do nothing.
    ${optcr}=    Read Word    0x40023C14
    Should Be Equal As Integers    ${{ ${optcr} & 1 }}    1
    Execute Command    sysbus WriteDoubleWord 0x40023C08 0x08192A3B
    Execute Command    sysbus WriteDoubleWord 0x40023C08 0x4C5D6E7F
    ${optcr}=    Read Word    0x40023C14
    Should Be Equal As Integers    ${{ ${optcr} & 1 }}    1    unlocked after protect_lock_until_reset()

EM-14 Erase Of A Write-Protected Sector Is Refused
    # Provisioned values plus WRP on S8, the first sector of slot B.
    Node In Recovery With Option Bytes    ${PROVISIONED_S8}
    ${r}=    Request    1002
    Should Be Equal    ${r}    5002003201F4
    # The golden slot is refused before any flash access: it needs
    # SecurityAccess, which this build does not have (SB-UDS-12).
    ${r}=    Request    3101FF0044080E000000020000
    Should Be Equal    ${r}    7F3133
    # Slot B: the erase reaches the flash controller, S8 is write-protected,
    # WRPERR is reported and the node answers 0x72 (SB-PROT-02).
    ${r}=    Request    3101FF00440808000000060000
    Should Be Equal    ${r}    7F3172
