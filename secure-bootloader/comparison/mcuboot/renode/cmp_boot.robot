*** Settings ***
Documentation     M10 comparison in Renode (SB-CMP-02): this bootloader and MCUboot measured the same
...               way on the same emulated STM32F4 Discovery (this repo's platform and models).
...               Boot cost is the number of instructions Renode executes from the bootloader's
...               Reset_Handler to the application's entry, on the first boot and on a second boot
...               after a reset (this bootloader built without the dev 200 ms boot-catch
...               window, build/fw-measure). Flash work during an MCUboot swap-move upgrade is counted at the
...               flash controller. Images are prepared by comparison/mcuboot/measure.sh.
...               Renode counts instructions, not cycles: no wait states, no ART cache. The
...               silicon timing is HIL-20's.
Library           OperatingSystem
Resource          ${CURDIR}/../../../test/renode/common.resource
Test Teardown     Reset Emulation

*** Variables ***
${MB}             ${ROOT}/build/mcuboot
${IMG}            ${ROOT}/build/mcuboot/renode
${HOOKS}          ${CURDIR}
${FWM}            ${ROOT}/build/fw-measure/firmware

*** Keywords ***
Word At
    [Arguments]    ${file}    ${off}
    ${w}=    Evaluate    struct.unpack('<I', open(r'${file}', 'rb').read()[${off}:${off} + 4])[0] & ~1    modules=struct
    RETURN    ${w}

Node With Marks
    [Arguments]    ${bootloader_elf}    ${vectors}    ${app_bin}    ${log}
    Set Test Variable    ${BOOTLOADER}    ${bootloader_elf}
    Create Node    tester=False
    Remove File    ${log}
    ${reset}=    Word At    ${vectors}    4
    ${entry}=    Word At    ${app_bin}    0x204
    ${imp}=    Set Variable    import sys; sys.path.insert(0, r'${HOOKS}'); import cmp_hooks
    Execute Command    cpu AddHook ${reset} "${imp}; cmp_hooks.mark(self, 'R', r'${log}')"
    Execute Command    cpu AddHook ${entry} "${imp}; cmp_hooks.mark(self, 'E', r'${log}')"

Wait For Entries
    [Arguments]    ${log}    ${n}
    Wait Until Keyword Succeeds    180s    1s    Entries At Least    ${log}    ${n}

Entries At Least
    [Arguments]    ${log}    ${n}
    ${t}=    Get File    ${log}
    ${c}=    Evaluate    sum(1 for l in """${t}""".splitlines() if l.startswith('E'))
    Should Be True    ${c} >= ${n}

Two Boots
    [Arguments]    ${case}    ${log}
    Start Emulation
    Wait For Entries    ${log}    1
    Execute Command    machine Reset
    Wait For Entries    ${log}    2
    Execute Command    pause
    ${t}=    Get File    ${log}
    ${r}=    Evaluate    [int(l.split()[1]) for l in """${t}""".splitlines() if l.startswith('R')]
    ${e}=    Evaluate    [int(l.split()[1]) for l in """${t}""".splitlines() if l.startswith('E')]
    # The R mark nearest before each E is that boot's start.
    ${b1}=    Evaluate    ${e}[0] - max(x for x in ${r} if x <= ${e}[0])
    ${b2}=    Evaluate    ${e}[1] - max(x for x in ${r} if x <= ${e}[1])
    Append To File    ${IMG}/results.txt    ${case} boot1=${b1} boot2=${b2}\n
    Log    ${case}: first boot ${b1} instructions, second boot ${b2}    console=True

*** Test Cases ***
CMP Boot This Bootloader Small App
    Node With Marks    ${FWM}/bootloader.elf    ${FWM}/bootloader.bin
    ...    ${FWM}/app_v1_A.tsn    ${IMG}/tsn_small.log
    Execute Command    sysbus LoadBinary @${FWM}/app_v1_A.tsn ${SLOT_A}
    Two Boots    tsn_small    ${IMG}/tsn_small.log

CMP Boot This Bootloader 64 KB App
    Node With Marks    ${FWM}/bootloader.elf    ${FWM}/bootloader.bin
    ...    ${IMG}/tsn_64k.tsn    ${IMG}/tsn_64k.log
    Execute Command    sysbus LoadBinary @${IMG}/tsn_64k.tsn ${SLOT_A}
    Two Boots    tsn_64k    ${IMG}/tsn_64k.log

CMP Boot MCUboot Direct XIP Small App
    Node With Marks    ${MB}/direct-xip/mcuboot/zephyr/zephyr.elf    ${MB}/direct-xip/mcuboot/zephyr/zephyr.bin
    ...    ${IMG}/dx_small.bin    ${IMG}/dx_small.log
    Execute Command    sysbus LoadBinary @${IMG}/dx_small.bin ${SLOT_A}
    Two Boots    mcuboot_directxip_small    ${IMG}/dx_small.log

CMP Boot MCUboot Direct XIP 64 KB App
    Node With Marks    ${MB}/direct-xip/mcuboot/zephyr/zephyr.elf    ${MB}/direct-xip/mcuboot/zephyr/zephyr.bin
    ...    ${IMG}/dx_64k.bin    ${IMG}/dx_64k.log
    Execute Command    sysbus LoadBinary @${IMG}/dx_64k.bin ${SLOT_A}
    Two Boots    mcuboot_directxip_64k    ${IMG}/dx_64k.log

CMP Boot MCUboot Swap Move Small App
    Node With Marks    ${MB}/swap-move/mcuboot/zephyr/zephyr.elf    ${MB}/swap-move/mcuboot/zephyr/zephyr.bin
    ...    ${IMG}/sm_v1.bin    ${IMG}/sm_small.log
    Execute Command    sysbus LoadBinary @${IMG}/sm_v1.bin ${SLOT_A}
    Two Boots    mcuboot_swapmove_small    ${IMG}/sm_small.log

CMP Upgrade MCUboot Swap Move Counts Erases
    # v1 in the primary slot, v2 marked pending in the secondary: the next boot swaps
    # them. MCUboot programs this flash one byte at a time, so the erase counter rides on
    # the FLASH_CR hook every node already has (the sector 4/5 erase fix) instead of adding
    # a second Python call per write, and it writes to its file only when an erase starts.
    Node With Marks    ${MB}/swap-move/mcuboot/zephyr/zephyr.elf    ${MB}/swap-move/mcuboot/zephyr/zephyr.bin
    ...    ${IMG}/sm_v2_pending.bin    ${IMG}/sm_upgrade.log
    Remove File    ${IMG}/sm_upgrade.flash
    Create File    ${IMG}/sm_upgrade.flash
    # Renode's flash starts as zeros; silicon starts erased. Both slots start at 0xFF here.
    Execute Command    sysbus LoadBinary @${IMG}/ff_slots.bin ${SLOT_A}
    Execute Command    sysbus LoadBinary @${IMG}/sm_v1.bin ${SLOT_A}
    Execute Command    sysbus LoadBinary @${IMG}/sm_v2_pending.bin 0x080A0000
    # Insert the paths once: this hook runs twice per programmed byte, and an unconditional
    # sys.path.insert grows the list on every call, which made the first attempts quadratic.
    ${imp}=    Set Variable    import sys; [sys.path.insert(0, d) for d in (r'${TSN_RENODE}', r'${HOOKS}') if d not in sys.path]; import flash_erase_fix, cmp_hooks
    Execute Command    sysbus.flash_controller RemoveBeforeWriteDoubleWordHook 0x10
    Execute Command    sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x10 "${imp}; value = cmp_hooks.erases(flash_erase_fix.cr_write(value), r'${IMG}/sm_upgrade.flash')"
    Start Emulation
    Wait Until Keyword Succeeds    60 min    10s    Entries At Least    ${IMG}/sm_upgrade.log    1
    Execute Command    pause
    ${t}=    Get File    ${IMG}/sm_upgrade.log
    ${f}=    Get File    ${IMG}/sm_upgrade.flash
    ${er}=    Evaluate    sum(1 for l in """${f}""".splitlines() if l.startswith('ERASE'))
    ${seq}=    Evaluate    [int(l.split('sector=')[1].split()[0]) for l in """${f}""".splitlines() if l.startswith('ERASE')]
    ${r}=    Evaluate    [int(l.split()[1]) for l in """${t}""".splitlines() if l.startswith('R')]
    ${e}=    Evaluate    [int(l.split()[1]) for l in """${t}""".splitlines() if l.startswith('E')]
    ${b}=    Evaluate    ${e}[0] - max(x for x in ${r} if x <= ${e}[0])
    Append To File    ${IMG}/results.txt    mcuboot_swapmove_upgrade erases=${er} sequence=${seq} boot=${b}\n
    Log    swap-move upgrade: ${er} erases, sectors in order ${seq}, ${b} instructions    console=True
    Should Be True    ${er} > 0    the swap erased nothing: the upgrade did not run
